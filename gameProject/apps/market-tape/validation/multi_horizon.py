"""Compare separate 5, 10 and 15 minute forecasts from causally sampled trades."""
from __future__ import annotations

import argparse
import csv
from dataclasses import dataclass
from datetime import date
from glob import glob
import json
import math
from pathlib import Path
import re
from zipfile import ZipFile

import numpy as np

from direction_15m import (
    MINUTE, bootstrap, fit_direction, fit_ridge, predict, predict_direction, read_prices, score,
)

HORIZONS = (5, 10, 15)
COVERAGE = 0.8
MIN_HOLDOUT_DAYS = 15
BAND_STYLES = ("fixed", "adaptive_30m", "adaptive_fast_blend")
SHORT_LOOKBACK_MINUTES = 5
MIN_PER_MINUTE_VARIANCE = 0.0002**2 / 15.0
DIRECTION_EVENTS = ("up", "down", "flat")


@dataclass
class Samples:
    features: np.ndarray
    scale: np.ndarray
    fast_scale: np.ndarray
    actual: np.ndarray
    clock: np.ndarray


def read_okx_trades(path: Path) -> tuple[np.ndarray, np.ndarray]:
    with ZipFile(path) as archive:
        members = [name for name in archive.namelist() if name.lower().endswith(".csv")]
        if len(members) != 1:
            raise ValueError(f"Expected one CSV member in {path.name}")
        with archive.open(members[0]) as source:
            header = next(csv.reader([source.readline().decode("utf-8-sig").strip()]))
            fields = [name.split("/", 1)[0].strip().lower() for name in header]
            try:
                cols = tuple(fields.index(key) for key in ("created_time", "price", "trade_id"))
            except ValueError as exc:
                raise ValueError(f"Missing OKX execution field in {path.name}") from exc
            rows = np.loadtxt(source, delimiter=",", usecols=cols, quotechar='"', ndmin=1,
                              dtype=[("ts", np.int64), ("price", np.float64), ("id", np.int64)])
    if not rows.size or np.any(rows["ts"] <= 0) or not np.all(np.isfinite(rows["price"]) & (rows["price"] > 0)):
        raise ValueError(f"Invalid OKX execution prices or timestamps in {path.name}")
    order = np.lexsort((rows["id"], rows["ts"]))
    return rows["ts"][order], rows["price"][order, None]


def observations(ts: np.ndarray, ticks: np.ndarray, horizon: int, stride: int) -> Samples:
    empty = Samples(np.empty((0, 10)), np.empty(0), np.empty(0), np.empty(0), np.empty(0))
    if ts.size < 2 or ts[-1] - ts[0] < (horizon + 30) * MINUTE:
        return empty
    clocks = np.arange((ts[0] + MINUTE - 1) // MINUTE * MINUTE, ts[-1] + 1, MINUTE)
    cutoff_rows = np.searchsorted(ts, clocks, side="right") - 1
    origins = np.arange(30, clocks.size)
    origins = origins[(clocks[origins] // MINUTE) % stride == 0]
    past = cutoff_rows[origins[:, None] - np.arange(31)]
    anchors = past[:, 0]
    target_time = ts[anchors] + horizon * MINUTE
    targets = np.searchsorted(ts, target_time, side="right") - 1
    gap = np.r_[0, np.cumsum(np.diff(ts) > 45_000)]
    valid = (
        (clocks[origins] - ts[anchors] <= 10_000)
        & (target_time <= ts[-1])
        & (ts[targets] > clocks[origins])
        & (target_time - ts[targets] <= 10_000)
        & (gap[targets] == gap[past[:, -1]])
    )
    origins, past, targets = origins[valid], past[valid], targets[valid]
    log_price = np.log(ticks[past, 0])
    squares = np.diff(log_price, axis=1) ** 2
    slow = np.mean(squares, axis=1)
    fast = 0.65 * np.mean(squares[:, :5], axis=1) + 0.35 * slow
    scale = np.maximum(0.0002, np.sqrt(horizon * slow))
    fast_scale = np.maximum(0.0002, np.sqrt(horizon * fast))
    moves = [(log_price[:, a] - log_price[:, b]) / scale
             for a, b in ((0, 1), (1, 5), (5, 10), (10, 20), (20, 30))]
    accumulated = np.vstack((np.zeros(3), np.cumsum(ticks[:, 1:4], axis=0)))
    volumes = [accumulated[past[:, a] + 1] - accumulated[past[:, b] + 1]
               for a, b in ((0, 1), (1, 5), (5, 15), (15, 30))]
    flow = [(v[:, 0] - v[:, 1]) / np.maximum(v.sum(axis=1), 1e-12) for v in volumes]
    recent = np.maximum((volumes[0] + volumes[1]).sum(axis=1) / 5.0, 1e-12)
    earlier = np.maximum((volumes[2] + volumes[3]).sum(axis=1) / 25.0, 1e-12)
    features = np.clip(np.column_stack((*moves, *flow, np.log(recent / earlier))), -8, 8)
    actual = np.log(ticks[targets, 0]) - log_price[:, 0]
    return Samples(features, scale, fast_scale, actual, clocks[origins])


def relative_observations(ts: np.ndarray, ticks: np.ndarray, horizon: int, lookback_minutes: int) -> Samples:
    empty = Samples(np.empty((0, 0)), np.empty(0), np.empty(0), np.empty(0), np.empty(0))
    if ts.size < 2 or ts[-1] - ts[0] < (horizon + lookback_minutes) * MINUTE:
        return empty
    stride = horizon * MINUTE
    first = ((ts[0] + lookback_minutes * MINUTE + stride - 1) // stride) * stride
    origins = np.arange(first, ts[-1] + 1, stride)
    anchor = np.searchsorted(ts, origins, side="right") - 1
    price_times = ts[anchor, None] - np.arange(lookback_minutes + 1) * MINUTE
    past = np.searchsorted(ts, price_times, side="right") - 1
    target_time = ts[anchor] + horizon * MINUTE
    target = np.searchsorted(ts, target_time, side="right") - 1
    gap = np.r_[0, np.cumsum(np.diff(ts) > 45_000)]
    valid = (
        (origins - ts[anchor] <= 10_000)
        & np.all((past >= 0) & (price_times - ts[past] <= 10_000), axis=1)
        & (target_time <= ts[-1])
        & (ts[target] > origins)
        & (target_time - ts[target] <= 10_000)
        & (gap[target] == gap[past[:, -1]])
    )
    origins, past, target = origins[valid], past[valid], target[valid]
    log_price = np.log(ticks[past, 0])
    scale = np.sqrt(horizon * np.maximum(np.mean(np.diff(log_price, axis=1)**2, axis=1),
                                        MIN_PER_MINUTE_VARIANCE))
    actual = np.log(ticks[target, 0]) - log_price[:, 0]
    return Samples(np.empty((len(actual), 0)), scale, scale, actual, origins)


def paired_relative_intervals(short: Samples, long: Samples, short_factor: float, long_factor: float,
                              fixed_factor: float, test_days: np.ndarray) -> dict:
    _, i_short, i_long = np.intersect1d(short.clock, long.clock, assume_unique=True, return_indices=True)
    if not i_short.size:
        return {}
    short_subset = Samples(short.features[i_short], short.scale[i_short], short.fast_scale[i_short],
                           short.actual[i_short], short.clock[i_short])
    long_subset = Samples(long.features[i_long], long.scale[i_long], long.fast_scale[i_long],
                          long.actual[i_long], long.clock[i_long])
    combined_width = short.scale * short_factor
    combined_width[i_short] = long.scale[i_long] * long_factor
    combined = Samples(short.features, combined_width, combined_width, short.actual, short.clock)
    baseline_score = interval_losses(np.full(len(short.actual), fixed_factor), short.actual)[2]
    adaptive_score = interval_losses(combined_width, short.actual)[2]
    return {
        "adaptive_5m": interval_statistics("adaptive_30m", short_factor, short_subset),
        "adaptive_30m": interval_statistics("adaptive_30m", long_factor, long_subset),
        "fallback_5m_or_30m_all_origins": interval_statistics("adaptive_30m", 1.0, combined),
        "fallback_score_gain_95_ci_bp": score_gain_interval(baseline_score - adaptive_score, test_days),
    }


def reference_interval(ts: np.ndarray, ticks: np.ndarray, horizon: int,
                       lookback_minutes: int, factor: float) -> dict:
    if not ts.size:
        return {}
    anchor = int(ts[-1])
    targets = anchor - np.arange(lookback_minutes + 1) * MINUTE
    indices = np.searchsorted(ts, targets, side="right") - 1
    if (indices[-1] < 0 or np.any(targets - ts[indices] > 10_000)
            or np.any(np.diff(ts[indices[-1]:]) > 45_000)):
        return {}
    prices = ticks[indices, 0]
    variance = max(float(np.mean(np.diff(np.log(prices))**2)), MIN_PER_MINUTE_VARIANCE)
    width = factor * math.sqrt(horizon * variance)
    return {
        "origin_ms": anchor, "target_ms": anchor + horizon * MINUTE,
        "anchor": float(prices[0]), "low": prices[0] * math.exp(-width),
        "high": prices[0] * math.exp(width), "lookback_minutes": lookback_minutes,
    }


def merge(batches: list[tuple[str, Samples]]) -> tuple[Samples, np.ndarray]:
    if not batches:
        raise ValueError("A chronological split has no eligible forecasts")
    return (
        Samples(*(np.concatenate([getattr(samples, name) for _, samples in batches], axis=0)
                  for name in ("features", "scale", "fast_scale", "actual", "clock"))),
        np.concatenate([np.full(len(samples.actual), day) for day, samples in batches]),
    )


def candidate_fit(variant: tuple, train: Samples) -> tuple | None:
    method, columns, penalty = variant
    if method in ("momentum", "reversion"):
        return None
    fit = fit_ridge if method == "ridge" else fit_direction
    x = train.features[:, columns]
    return fit(x, train.actual / train.scale, x.shape[1], penalty)


def candidate_predict(variant: tuple, fitted: tuple | None, data: Samples) -> np.ndarray:
    method, columns, _ = variant
    if method in ("momentum", "reversion"):
        prior_move = (data.features[:, 0] + data.features[:, 1]) * data.scale
        return prior_move * (0.5 if method == "momentum" else -0.5)
    apply = predict if method == "ridge" else predict_direction
    return apply(data.features[:, columns], data.scale, fitted)


def band_scale(style: str, data: Samples) -> np.ndarray:
    if style == "fixed":
        return np.ones_like(data.scale)
    if style == "adaptive_30m":
        return data.scale
    return data.fast_scale


def calibrate(style: str, data: Samples) -> float:
    scores = np.sort(np.abs(data.actual) / band_scale(style, data))
    return float(scores[min(len(scores), math.ceil((len(scores) + 1) * COVERAGE)) - 1])


def interval_statistics(style: str, factor: float, data: Samples) -> dict:
    log_width = factor * band_scale(style, data)
    covered, width, score = interval_losses(log_width, data.actual)
    return {
        "factor": factor,
        "n": len(data.actual),
        "coverage": float(covered.mean()),
        "mean_width_bp": float(width.mean()),
        "interval_score_bp": float(score.mean()),
    }


def interval_losses(log_width: np.ndarray, log_actual: np.ndarray) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    lo = np.expm1(-log_width)
    hi = np.expm1(log_width)
    actual = np.expm1(log_actual)
    width = (hi - lo) * 10_000
    miss = (np.maximum(lo - actual, 0) + np.maximum(actual - hi, 0)) * 10_000
    return (lo <= actual) & (actual <= hi), width, width + (2 / (1 - COVERAGE)) * miss


def score_gain_interval(gain: np.ndarray, days: np.ndarray) -> list:
    unique, groups = np.unique(days, return_inverse=True)
    if len(unique) < 2:
        return [None, None]
    counts = np.bincount(groups)
    gain_sums = np.bincount(groups, weights=gain)
    rng = np.random.default_rng(2026)
    resampled = rng.multinomial(len(unique), np.full(len(unique), 1 / len(unique)), size=4000)
    return np.quantile((resampled @ gain_sums) / (resampled @ counts), [0.025, 0.975]).tolist()


def endpoint_probability_report(development: np.ndarray, holdout: np.ndarray,
                                forward: np.ndarray | None = None) -> dict:
    """Fit base frequencies on mature development outcomes and score unchanged on holdout."""
    def counts(actual: np.ndarray) -> np.ndarray:
        return np.array(((actual > 0).sum(), (actual < 0).sum(), (actual == 0).sum()))

    def named(values: np.ndarray) -> dict:
        return dict(zip(DIRECTION_EVENTS, values.tolist()))

    def evaluate(probabilities: np.ndarray, observed: np.ndarray) -> dict:
        relative = observed / observed.sum()
        above, below = observed[:2]
        moving_up = probabilities[0] / probabilities[:2].sum()
        moving_outcomes = int(above + below)
        moving_brier = None
        if moving_outcomes:
            moving_brier = float((above * (1 - moving_up)**2 + below * moving_up**2) / moving_outcomes)
        return {
            "brier": float(np.sum(probabilities**2 + relative * (1 - 2 * probabilities))),
            "log_loss": float(-np.dot(relative, np.log(probabilities))),
            "moving_outcomes": moving_outcomes,
            "moving_brier": moving_brier,
        }

    fitted, observed = counts(development), counts(holdout)
    posterior = (fitted + 0.5) / (fitted.sum() + 1.5)
    neutral = np.array(((1 - posterior[2]) / 2, (1 - posterior[2]) / 2, posterior[2]))
    result = {
        "pseudocount_each": 0.5,
        "development_counts": named(fitted),
        "historical_probabilities": named(posterior),
        "equal_direction_probabilities": named(neutral),
        "holdout_counts": named(observed),
        "holdout_frequencies": named(observed / observed.sum()),
        "holdout_scores": {
            "historical": evaluate(posterior, observed),
            "equal_direction": evaluate(neutral, observed),
        },
    }
    if forward is not None and forward.size:
        later = counts(forward)
        result["forward_counts"] = named(later)
        result["forward_scores"] = {
            "historical": evaluate(posterior, later),
            "equal_direction": evaluate(neutral, later),
        }
    return result


def evaluate_horizon(data: dict, horizon: int, last_feed: tuple | None) -> dict:
    train_direction, _ = merge(data["train_direction"])
    train_interval, _ = merge(data["train_interval"])
    selection, _ = merge(data["selection"])
    test, test_days = merge(data["test"])
    predictors = []
    tested = []
    feature_sets = {
        "price": tuple(range(5)),
        "signed_flow": tuple(range(5, 10)),
        "price_and_signed_flow": tuple(range(10)),
    }
    for feature_name, columns in feature_sets.items():
        for method in ("ridge", "logistic"):
            for penalty in (0.025, 0.25):
                predictors.append((f"{method}_{feature_name}_{penalty}", (method, columns, penalty)))
    predictors.extend([(method, (method, (), 0.0)) for method in ("momentum", "reversion")])
    selected = None
    best_rank = (True, math.inf)
    for model, variant in predictors:
        fitted = candidate_fit(variant, train_direction)
        metrics = score(selection.actual, candidate_predict(variant, fitted, selection))
        tested.append({"model": model, **metrics})
        rank = (not (metrics["improvement_bp"] > 0 and (metrics["balanced_accuracy"] or 0) > 0.5),
                metrics["mae_bp"])
        if rank < best_rank:
            best_rank = rank
            selected = (model, variant, fitted, metrics)

    name, variant, fitted, validation = selected
    expected = candidate_predict(variant, fitted, test)
    direction = {**score(test.actual, expected), **bootstrap(test.actual, expected, test_days)}
    dates = np.unique(test_days)
    by_day = {day: score(test.actual[test_days == day], expected[test_days == day]) for day in dates}
    halves = [score(test.actual[mask], expected[mask]) for block in np.array_split(dates, 2)
              if block.size for mask in [np.isin(test_days, block)]]
    gain = direction["gain_95_ci_bp"][0]
    accuracy = direction["balanced_accuracy_95_ci"][0]
    gates = {
        "selection_beats_baseline_and_half_accuracy": not best_rank[0],
        "paired_day_block_gain_lower_above_zero": gain is not None and gain > 0,
        "day_block_balanced_hit_lower_above_half": accuracy is not None and accuracy > 0.5,
        "at_least_15_holdout_dates": len(dates) >= MIN_HOLDOUT_DAYS,
        "both_chronological_halves_improve": len(halves) == 2 and all(
            part["improvement_bp"] > 0 and (part["balanced_accuracy"] or 0) > 0.5 for part in halves),
    }

    interval_selection = {
        style: interval_statistics(style, calibrate(style, train_interval), selection)
        for style in BAND_STYLES
    }
    band = min(interval_selection, key=lambda style: interval_selection[style]["interval_score_bp"])
    development, _ = merge(data["train_interval"] + data["selection"])
    factors = {style: calibrate(style, development) for style in BAND_STYLES}
    interval_holdout = {style: interval_statistics(style, factors[style], test) for style in BAND_STYLES}
    short_development, _ = merge(data["short_train"] + data["short_selection"])
    short_test, short_test_days = merge(data["short_test"])
    short_fixed = calibrate("fixed", short_development)
    short_factor = calibrate("adaptive_30m", short_development)
    long_development, _ = merge(data["long_train"] + data["long_selection"])
    long_test, _ = merge(data["long_test"])
    long_factor = calibrate("adaptive_30m", long_development)
    result = {
        "horizon_minutes": horizon,
        "origins": {"fit": len(train_direction.actual), "selection": len(selection.actual),
                    "interval_development": len(development.actual), "holdout": len(test.actual)},
        "direction": {"selection_candidates": tested, "selected": {"model": name, **validation},
                      "holdout": direction, "per_day": by_day, "chronological_halves": halves,
                      "promotion_checks": gates, "promote": all(gates.values())},
        "endpoint_probabilities": endpoint_probability_report(short_development.actual, short_test.actual,
            merge(data["short_forward"])[0].actual if data["short_forward"] else None),
        "interval": {"nominal_target": COVERAGE, "selection": interval_selection,
                     "selected": band, "holdout": interval_holdout,
                     "short_warmup": {
                         "lookback_minutes": SHORT_LOOKBACK_MINUTES,
                         "per_minute_variance_floor": MIN_PER_MINUTE_VARIANCE,
                         "development_origins": len(short_development.actual),
                         "holdout": {
                             "fixed": interval_statistics("fixed", short_fixed, short_test),
                             "adaptive_5m": interval_statistics("adaptive_30m", short_factor, short_test),
                         },
                         "paired_30m_cohort": paired_relative_intervals(
                             short_test, long_test, short_factor, long_factor, short_fixed, short_test_days),
                         "long_development_origins": len(long_development.actual),
                     }},
    }
    if data["forward"]:
        forward, _ = merge(data["forward"])
        result["direction"]["frozen_forward"] = score(
            forward.actual, candidate_predict(variant, fitted, forward))
    for stage, factor, style_key in (
        ("short_forward", short_factor, "frozen_forward_5m"),
        ("long_forward", long_factor, "frozen_forward_30m"),
    ):
        if data[stage]:
            forward, _ = merge(data[stage])
            result["interval"][style_key] = interval_statistics("adaptive_30m", factor, forward)
    if last_feed is not None:
        result["interval"]["last_archived_reference"] = (
            reference_interval(*last_feed, horizon, 30, long_factor)
            or reference_interval(*last_feed, horizon, 5, short_factor))
    return result


def evaluate(args: argparse.Namespace) -> dict:
    batches = {h: {stage: [] for stage in (
        "train_direction", "train_interval", "selection", "test", "short_train", "short_selection", "short_test",
        "long_train", "long_selection", "long_test", "forward", "short_forward", "long_forward")}
               for h in HORIZONS}
    counts = {stage: {"days": 0, "trades": 0} for stage in ("train", "selection", "test")}
    files = []
    seen = set()
    raw = {}
    for pattern in args.raw_archive or []:
        filenames = sorted(glob(pattern))
        if not filenames:
            raise ValueError(f"No raw archives match {pattern}")
        for filename in filenames:
            path = Path(filename)
            match = re.fullmatch(r"(.+)-trades-(\d{4}-\d{2}-\d{2})\.zip", path.name)
            if not match:
                raise ValueError(f"Expected a dated OKX raw ZIP: {path.name}")
            symbol, day = match.groups()
            key = symbol, date.fromisoformat(day)
            if key in raw:
                raise ValueError(f"Duplicate raw archive {path.name}")
            raw[key] = path
    for pattern in args.archive:
        for filename in sorted(glob(pattern)):
            path = Path(filename)
            match = re.fullmatch(r"(.+)_(\d{4}-\d{2}-\d{2})\.csv", path.name)
            if not match:
                raise ValueError(f"Date is missing from {path.name}")
            symbol, day_text = match.groups()
            day = date.fromisoformat(day_text)
            if not args.start <= day <= args.test_through:
                continue
            if day in seen:
                raise ValueError(f"Duplicate archive day {day}")
            seen.add(day)
            ts, ticks, n = read_prices(path)
            relative_ts, relative_ticks = ts, ticks
            relative_source = path.name
            if raw:
                source = raw.get((symbol, day))
                if source is None:
                    raise ValueError(f"Missing raw archive for {path.name}")
                relative_ts, relative_ticks = read_okx_trades(source)
                if len(relative_ts) != n or relative_ts[-1] != ts[-1]:
                    raise ValueError(f"Raw and normalized executions differ for {path.name}")
                relative_source = source.name
            stage = "train" if day <= args.train_through else "selection" if day <= args.select_through else "test"
            counts[stage]["days"] += 1
            counts[stage]["trades"] += n
            files.append({"archive": path.name, "relative_interval_archive": relative_source,
                          "date": str(day), "stage": stage, "trades": n})
            for horizon in HORIZONS:
                sets = [(stage, horizon)] if stage != "train" else [("train_direction", 5), ("train_interval", horizon)]
                for label, stride in sets:
                    obs = observations(ts, ticks, horizon, stride)
                    if len(obs.actual):
                        batches[horizon][label].append((str(day), obs))
                for lookback, label in ((SHORT_LOOKBACK_MINUTES, "short_"), (30, "long_")):
                    history = relative_observations(relative_ts, relative_ticks, horizon, lookback)
                    if len(history.actual):
                        batches[horizon][label + stage].append((str(day), history))
    forward_files = []
    last_feed = None
    for pattern in args.forward_archive or []:
        filenames = sorted(glob(pattern))
        if not filenames:
            raise ValueError(f"No forward archives match {pattern}")
        for filename in filenames:
            path = Path(filename)
            match = re.search(r"(\d{4}-\d{2}-\d{2})\.csv$", path.name)
            if not match:
                raise ValueError(f"Date is missing from {path.name}")
            day = date.fromisoformat(match[1])
            if day <= args.test_through or day in seen:
                raise ValueError(f"Expected a distinct forward archive after the historical test: {path.name}")
            seen.add(day)
            ts, ticks, n = read_prices(path)
            if not ts.size:
                continue
            forward_files.append({"archive": path.name, "date": str(day), "trades": n,
                                  "first_ms": int(ts[0]), "last_ms": int(ts[-1])})
            if last_feed is None or ts[-1] > last_feed[0][-1]:
                last_feed = ts, ticks
            for horizon in HORIZONS:
                for label, obs in (
                    ("forward", observations(ts, ticks, horizon, horizon)),
                    ("short_forward", relative_observations(ts, ticks, horizon, SHORT_LOOKBACK_MINUTES)),
                    ("long_forward", relative_observations(ts, ticks, horizon, 30)),
                ):
                    if len(obs.actual):
                        batches[horizon][label].append((str(day), obs))
    return {
        "split": {key: str(getattr(args, key)) for key in ("start", "train_through", "select_through", "test_through")},
        "counts": counts,
        "inputs": files,
        "forward_inputs": forward_files,
        "retrospective_15m": True,
        "horizons": [evaluate_horizon(batches[h], h, last_feed) for h in HORIZONS],
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive", action="append", required=True, help="repeat a glob of daily normalized CSVs")
    parser.add_argument("--raw-archive", action="append",
                        help="optional matching OKX ZIPs for execution-exact relative interval validation")
    parser.add_argument("--forward-archive", action="append", help="optional independent later archive; never used to fit or select")
    for arg, default in (("start", "2026-11-21"), ("train-through", "2026-11-27"),
                         ("select-through", "2026-12-01"), ("test-through", "2026-12-06")):
        parser.add_argument("--" + arg, type=date.fromisoformat, default=default)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if not args.start <= args.train_through < args.select_through < args.test_through:
        parser.error("Expected chronological training, selection and test date ranges")
    try:
        result = evaluate(args)
        args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
    print(json.dumps({"counts": result["counts"], "horizons": [
        {"horizon_minutes": row["horizon_minutes"], "origins": row["origins"], "direction": {
            "selected": row["direction"]["selected"], "holdout": row["direction"]["holdout"],
            "promote": row["direction"]["promote"]}, "interval": row["interval"],
         "endpoint_probabilities": row["endpoint_probabilities"]}
        for row in result["horizons"]
    ]}, indent=2))


if __name__ == "__main__":
    main()
