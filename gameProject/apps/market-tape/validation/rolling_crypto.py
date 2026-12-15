"""Locked chronological validation of OKX spot executions at 5, 10 and 15 minutes."""
from __future__ import annotations

import argparse
import csv
from dataclasses import dataclass
from datetime import date, datetime, time, timedelta
import json
from pathlib import Path
from zipfile import ZipFile

import numpy as np

from direction_15m import MINUTE, fit_direction, predict_direction, read_prices, score
from multi_horizon import (
    COVERAGE, DIRECTION_EVENTS, HORIZONS, Samples, calibrate, interval_losses, merge,
    relative_observations, score_gain_interval,
)
from normalize_okx_direction import ARCHIVE, ARCHIVE_ZONE

SHORT_LOOKBACK = 5
LONG_LOOKBACK = 30
FEATURES = ("return_0_1m", "return_1_3m", "return_3_5m",
            "signed_flow_0_1m", "signed_flow_1_3m", "signed_flow_3_5m")
PENALTY = 0.25
HISTORICAL_WINDOWS = 192
SMOOTHING = 0.5
MIN_HISTORICAL_WINDOWS = 30
MIN_FIT_DAYS = 7
MIN_TEST_DAYS = 7
MIN_FOLDS = 3
MIN_ORIGINS_PER_PHASE = 100
COVERAGE_TOLERANCE = 0.05


@dataclass(frozen=True)
class Fold:
    name: str
    fit_start: date
    fit_end: date
    test_start: date
    test_end: date


@dataclass
class ArchiveDay:
    samples: Samples
    long_scale: np.ndarray
    window_ends: np.ndarray
    window_classes: np.ndarray


def parse_fold(raw: str) -> Fold:
    try:
        name, first, fit_last, test, last = raw.split(":")
        fold = Fold(name, *(date.fromisoformat(day) for day in (first, fit_last, test, last)))
    except ValueError as exc:
        raise argparse.ArgumentTypeError("use NAME:FIT_START:FIT_END:TEST_START:TEST_END (YYYY-MM-DD)") from exc
    if not fold.name or not fold.fit_start <= fold.fit_end < fold.test_start <= fold.test_end:
        raise argparse.ArgumentTypeError("each fold needs earlier fit days and at least one later test day")
    return fold


def classify(actual: np.ndarray) -> np.ndarray:
    return np.where(actual > 0, 0, np.where(actual < 0, 1, 2))


def read_archive(path: Path, symbol: str) -> tuple[np.ndarray, np.ndarray, int]:
    with ZipFile(path) as archive:
        names = [name for name in archive.namelist() if name.lower().endswith(".csv")]
        if len(names) != 1:
            raise ValueError(f"{path}: expected one CSV of OKX executions")
        with archive.open(names[0]) as source:
            header = next(csv.reader([source.readline().decode("utf-8-sig").strip()]))
            fields = [name.split("/", 1)[0].strip().lower() for name in header]
            required = ("created_time", "trade_id", "price", "size", "side", "instrument_name")
            if not set(required) <= set(fields):
                raise ValueError(f"{path}: missing OKX execution columns")
            rows = np.loadtxt(source, delimiter=",", usecols=tuple(fields.index(key) for key in required),
                              quotechar='"', ndmin=1, dtype=[("ts", "i8"), ("id", "i8"), ("price", "f8"),
                                                            ("size", "f8"), ("side", "S7"), ("symbol", "S32")])
    if (not rows.size or np.any(rows["symbol"] != symbol.encode()) or np.any(rows["id"] <= 0)
            or np.any(rows["price"] <= 0) or np.any(rows["size"] <= 0)):
        raise ValueError(f"{path}: invalid executions or wrong symbol")
    order = np.lexsort((rows["id"], rows["ts"]))
    rows = rows[order]
    if np.any((np.diff(rows["ts"]) == 0) & (np.diff(rows["id"]) == 0)):
        raise ValueError(f"{path}: duplicate OKX trade identifiers and timestamps")
    notional = rows["price"] * rows["size"]
    buys, sells, unknown = rows["side"] == b"buy", rows["side"] == b"sell", rows["side"] == b"unknown"
    if not np.all(np.isfinite(notional) & (buys | sells | unknown)):
        raise ValueError(f"{path}: invalid price, size or side")
    ticks = np.column_stack((rows["price"], buys * notional, sells * notional, unknown * notional))
    return rows["ts"].copy(), ticks, len(rows)


def direction_features(ts: np.ndarray, ticks: np.ndarray, volumes: np.ndarray, samples: Samples) -> np.ndarray:
    anchors = np.searchsorted(ts, samples.clock, side="right") - 1
    times = ts[anchors, None] - np.array([0, 1, 3, 5]) * MINUTE
    indices = np.searchsorted(ts, times, side="right") - 1
    moves = -np.diff(np.log(ticks[indices, 0]), axis=1) / samples.scale[:, None]
    changes = -np.diff(volumes[indices + 1], axis=1)
    flow = (changes[:, :, 0] - changes[:, :, 1]) / np.maximum(changes.sum(axis=2), 1e-12)
    return np.clip(np.column_stack((moves, flow)), -8.0, 8.0)


def archive_day(ts: np.ndarray, ticks: np.ndarray, volumes: np.ndarray, horizon: int) -> ArchiveDay:
    short = relative_observations(ts, ticks, horizon, SHORT_LOOKBACK)
    long = relative_observations(ts, ticks, horizon, LONG_LOOKBACK)
    short.features = direction_features(ts, ticks, volumes, short)
    long_scale = np.full(len(short.actual), np.nan)
    _, paired_short, paired_long = np.intersect1d(short.clock, long.clock, assume_unique=True,
                                                  return_indices=True)
    long_scale[paired_short] = long.scale[paired_long]

    # Match the historical frequency's aligned execution windows. Predictions and
    # intervals above target the latest execution's price plus exactly the horizon.
    if not ts.size:
        return ArchiveDay(short, long_scale, np.empty(0, dtype=np.int64), np.empty(0, dtype=int))
    span = horizon * MINUTE
    first = ((ts[0] + span - 1) // span) * span
    times = np.arange(first, ts[-1] + 1, span)
    rows = np.searchsorted(ts, times, side="right") - 1
    gaps = np.r_[0, np.cumsum(np.diff(ts) > 45_000)]
    fresh = times - ts[rows] <= 10_000
    valid = fresh[:-1] & fresh[1:] & (rows[:-1] < rows[1:]) & (gaps[rows[:-1]] == gaps[rows[1:]])
    moves = ticks[rows[1:], 0] - ticks[rows[:-1], 0]
    return ArchiveDay(short, long_scale, times[1:][valid], classify(moves[valid]))


def trailing_counts(clocks: np.ndarray, ends: np.ndarray, classes: np.ndarray, horizon: int) -> np.ndarray:
    span = horizon * MINUTE
    # The just-ending window is excluded, even if the price timestamp was earlier.
    lo = np.searchsorted(ends, clocks - HISTORICAL_WINDOWS * span, side="left")
    hi = np.searchsorted(ends, clocks, side="left")
    cumulative = np.vstack((np.zeros(3, dtype=int), np.cumsum(classes[:, None] == np.arange(3), axis=0)))
    return cumulative[hi] - cumulative[lo]


def frequencies(counts: np.ndarray) -> np.ndarray:
    return (counts + SMOOTHING) / (counts.sum(axis=-1, keepdims=True) + 3 * SMOOTHING)


def probability_split(moving_up: np.ndarray, flat: np.ndarray) -> np.ndarray:
    return np.column_stack(((1 - flat) * moving_up, (1 - flat) * (1 - moving_up), flat))


def paired_gain(gain: np.ndarray, days: np.ndarray) -> dict:
    if not len(gain):
        return {"n": 0, "mean": None, "day_block_95_ci": [None, None]}
    return {"n": len(gain), "mean": float(gain.mean()), "day_block_95_ci": score_gain_interval(gain, days)}


def score_forecasts(actual: np.ndarray, expected: np.ndarray, probabilities: dict[str, np.ndarray],
                    widths: dict[str, np.ndarray], days: np.ndarray) -> dict:
    classes = classify(actual)
    moved = classes != 2
    labels = classes[:, None] == np.arange(3)
    direction = score(actual, expected)
    direction["mae_gain_bp"] = paired_gain(
        (np.abs(np.expm1(actual)) - np.abs(np.expm1(actual) - np.expm1(expected))) * 10_000, days)
    common = np.all(np.isfinite(probabilities["rolling_frequency"]), axis=1)
    losses = {}
    proper_scores = {}
    for name, p in probabilities.items():
        losses[name] = np.sum((p - labels)**2, axis=1)
        conditional_up = p[:, 0] / p[:, :2].sum(axis=1)
        moving_brier = (conditional_up - labels[:, 0])**2
        proper_scores[name] = {
            "brier": float(losses[name][common].mean()) if common.any() else None,
            "moving_brier": float(moving_brier[common & moved].mean()) if (common & moved).any() else None,
            "mean_probabilities": dict(zip(DIRECTION_EVENTS, p[common].mean(axis=0).tolist()))
            if common.any() else None,
        }

    interval_scores = {}
    interval_losses_by_style = {}
    for name, width in widths.items():
        coverage, width_bp, loss = interval_losses(width, actual)
        valid = np.isfinite(width)
        interval_scores[name] = {"n": int(valid.sum()), "coverage": float(coverage[valid].mean()) if valid.any() else None,
                                 "mean_width_bp": float(width_bp[valid].mean()) if valid.any() else None,
                                 "winkler_bp": float(loss[valid].mean()) if valid.any() else None}
        interval_losses_by_style[name] = loss
    paired_30m = np.isfinite(widths["adaptive_30m"])
    return {
        "direction": direction,
        "probability": {
            "n": int(common.sum()),
            "actual_counts": dict(zip(DIRECTION_EVENTS, labels[common].sum(axis=0).tolist())),
            "models": proper_scores,
            "rolling_gain_vs_equal": paired_gain(
                (losses["equal_direction"] - losses["rolling_frequency"])[common], days[common]),
            "conditional_gain_vs_equal": paired_gain(
                (losses["equal_direction"] - losses["conditional"])[common], days[common]),
            "conditional_gain_vs_rolling": paired_gain(
                (losses["rolling_frequency"] - losses["conditional"])[common], days[common]),
        },
        "interval": {
            "models": interval_scores,
            "adaptive_5m_gain_vs_fixed_bp": paired_gain(
                interval_losses_by_style["fixed"] - interval_losses_by_style["adaptive_5m"], days),
            "adaptive_30m_gain_vs_fixed_bp": paired_gain(
                (interval_losses_by_style["fixed_on_30m"] - interval_losses_by_style["adaptive_30m"])[paired_30m],
                days[paired_30m]),
            "adaptive_fallback_gain_vs_fixed_bp": paired_gain(
                interval_losses_by_style["fixed"] - interval_losses_by_style["adaptive_fallback"], days),
            "adaptive_fallback_gain_vs_5m_bp": paired_gain(
                interval_losses_by_style["adaptive_5m"] - interval_losses_by_style["adaptive_fallback"], days),
        },
    }


def fit_fold(data: dict[str, ArchiveDay], fold: Fold, horizon: int) -> tuple[dict, dict | None]:
    labels = sorted(data)
    start, fit_end, test_start, end = (value.isoformat() for value in
                                      (fold.fit_start, fold.fit_end, fold.test_start, fold.test_end))
    available = [key for key in labels if start <= key <= fit_end or test_start <= key <= end]
    fit = [key for key in available if key <= fit_end and data[key].samples.actual.size]
    test = [key for key in available if key >= test_start and data[key].samples.actual.size]
    expected_days = {(first + timedelta(days=offset)).isoformat()
                     for first, last in ((fold.fit_start, fold.fit_end), (fold.test_start, fold.test_end))
                     for offset in range((last - first).days + 1)}
    metadata = {"fit_start": start, "fit_end_inclusive": fit_end,
                "test_start": test_start, "test_end_inclusive": end,
                "fit_archives_with_samples": len(fit), "test_archives_with_samples": len(test),
                "missing_archives": sorted(expected_days - set(available)),
                "fit_scheduled_origins": ((fold.fit_end - fold.fit_start).days + 1) * (1_440 // horizon),
                "test_scheduled_origins": ((fold.test_end - fold.test_start).days + 1) * (1_440 // horizon),
                "fit_origins": sum(len(data[key].samples.actual) for key in fit),
                "test_origins": sum(len(data[key].samples.actual) for key in test),
                "fit_origins_with_30m": sum(int(np.isfinite(data[key].long_scale).sum()) for key in fit),
                "test_origins_with_30m": sum(int(np.isfinite(data[key].long_scale).sum()) for key in test)}
    if not fit or not test:
        return metadata, None

    training, _ = merge([(key, data[key].samples) for key in fit])
    evaluation, days = merge([(key, data[key].samples) for key in test])
    train_long = np.concatenate([data[key].long_scale for key in fit])
    test_long = np.concatenate([data[key].long_scale for key in test])
    fitted = fit_direction(training.features, training.actual / training.scale, len(FEATURES), PENALTY)
    mean, std, beta, move_size = fitted
    logit = np.clip((evaluation.features - mean) / std @ beta[1:] + beta[0], -20, 20)
    conditional_up = 1 / (1 + np.exp(-logit))
    estimate = predict_direction(evaluation.features, evaluation.scale, fitted)

    window_ends = np.concatenate([data[key].window_ends for key in available])
    window_classes = np.concatenate([data[key].window_classes for key in available])
    counts = trailing_counts(evaluation.clock, window_ends, window_classes, horizon)
    rolling = frequencies(counts)
    rolling[counts.sum(axis=1) < MIN_HISTORICAL_WINDOWS] = np.nan
    flat = rolling[:, 2]
    probabilities = {"rolling_frequency": rolling,
                     "equal_direction": probability_split(np.full(len(flat), 0.5), flat),
                     "conditional": probability_split(conditional_up, flat)}

    fixed = calibrate("fixed", training)
    short = calibrate("adaptive_30m", training)
    long_ok = np.isfinite(train_long)
    long = None
    fixed_long = None
    if long_ok.any():
        long_fit = Samples(training.features[long_ok], train_long[long_ok], train_long[long_ok],
                           training.actual[long_ok], training.clock[long_ok])
        long = calibrate("adaptive_30m", long_fit)
        fixed_long = calibrate("fixed", long_fit)
    widths = {"fixed": np.full(len(estimate), fixed), "adaptive_5m": short * evaluation.scale}
    widths["adaptive_30m"] = test_long * long if long is not None else np.full(len(estimate), np.nan)
    available_long = np.isfinite(widths["adaptive_30m"])
    widths["fixed_on_30m"] = np.where(available_long, fixed_long, np.nan).astype(float)
    widths["adaptive_fallback"] = np.where(available_long, widths["adaptive_30m"], widths["adaptive_5m"])
    metadata["fit_parameters"] = {"fixed_log_half_width": fixed, "adaptive_5m_multiplier": short,
                                  "adaptive_30m_multiplier": long, "fixed_log_half_width_on_30m": fixed_long,
                                  "direction_standardization_mean": mean.tolist(),
                                  "direction_standardization_std": std.tolist(),
                                  "direction_logistic_intercept_and_coefficients": beta.tolist(),
                                  "direction_median_normalized_abs_move": move_size}
    return metadata, {"actual": evaluation.actual, "expected": estimate, "probabilities": probabilities,
                      "widths": widths, "days": days}


def pooled_predictions(predictions: list[dict]) -> dict:
    pooled = {name: np.concatenate([item[name] for item in predictions]) for name in ("actual", "expected", "days")}
    for group in ("widths", "probabilities"):
        pooled[group] = {name: np.concatenate([item[group][name] for item in predictions])
                         for name in predictions[0][group]}
    return pooled


def promotion(results: dict[str, dict], pooled: dict, forward_fold: str) -> dict:
    eligibility = {
        name: {"all_archives_available": not row["missing_archives"],
               "enough_fit_days": row["fit_archives_with_samples"] >= MIN_FIT_DAYS,
               "enough_test_days": row["test_archives_with_samples"] >= MIN_TEST_DAYS,
               "enough_5m_warmup_origins": min(row["fit_origins"], row["test_origins"]) >= MIN_ORIGINS_PER_PHASE,
               "enough_30m_warmup_origins": min(row["fit_origins_with_30m"], row["test_origins_with_30m"])
               >= MIN_ORIGINS_PER_PHASE}
        for name, row in results.items()
    }
    adequate = len(results) >= MIN_FOLDS and all(
        all(value for key, value in check.items() if key != "enough_30m_warmup_origins")
        for check in eligibility.values())
    long_adequate = adequate and all(check["enough_30m_warmup_origins"] for check in eligibility.values())
    checks = {"adequate_chronological_folds": adequate, "adequate_30m_warmup_origins": long_adequate,
              "per_fold_sample_checks": eligibility}
    if not adequate:
        return checks
    scores = [fold["scores"] for fold in results.values()]
    forward = results[forward_fold]["scores"]

    def stable(group: str, metric: str) -> bool:
        lower_bounds = (sample[group][metric]["day_block_95_ci"][0] for sample in (pooled, forward))
        return (all((row[group][metric]["mean"] or 0) > 0 for row in scores)
                and all(bound is not None and bound > 0 for bound in lower_bounds))

    def coverage(style: str) -> bool:
        readings = (row["interval"]["models"][style]["coverage"] for row in scores)
        return all(value is not None and abs(value - COVERAGE) <= COVERAGE_TOLERANCE for value in readings)

    conditional = (stable("probability", "conditional_gain_vs_equal")
                   and stable("probability", "conditional_gain_vs_rolling"))
    return {
        **checks,
        "directional_probabilities": conditional,
        "rolling_direction_vs_equal": stable("probability", "rolling_gain_vs_equal"),
        "directional_center": conditional and stable("direction", "mae_gain_bp") and all(
            (row["direction"]["balanced_accuracy"] or 0) > 0.5 for row in scores),
        "adaptive_5m": coverage("adaptive_5m") and stable("interval", "adaptive_5m_gain_vs_fixed_bp"),
        "adaptive_30m": long_adequate and coverage("adaptive_30m") and stable(
            "interval", "adaptive_30m_gain_vs_fixed_bp"),
        "adaptive_fallback": long_adequate and coverage("adaptive_fallback") and stable(
            "interval", "adaptive_fallback_gain_vs_fixed_bp"),
        "adaptive_30m_adds_to_5m": long_adequate and coverage("adaptive_fallback") and stable(
            "interval", "adaptive_fallback_gain_vs_5m_bp"),
    }


def evaluate(directories: list[Path], symbols: list[str], folds: list[Fold], bin_ms: int,
             *, exact: bool = False) -> dict:
    folds = sorted(folds, key=lambda fold: fold.fit_start)
    if not folds or len({fold.name for fold in folds}) != len(folds):
        raise ValueError("Fold names must be unique and at least one fold is required")
    if any(left.test_end >= right.fit_start for left, right in zip(folds, folds[1:])):
        raise ValueError("Fit and test dates must be disjoint across all folds")
    forward_fold = folds[-1].name
    result = {"plan": {"archive_timezone": "UTC+08:00", "exact_raw_executions": exact,
                       "execution_bin_ms": None if exact else bin_ms,
                       "forward_fold": forward_fold, "direction_features": list(FEATURES),
                       "logistic_penalty": PENALTY, "historical_windows": HISTORICAL_WINDOWS,
                       "historical_frequency_excludes_archive_boundaries": True,
                       "scheduled_origins_include_archive_boundary_slots": True,
                       "flat_prior_smoothing_each": SMOOTHING, "nominal_interval_coverage": COVERAGE,
                       "coverage_tolerance": COVERAGE_TOLERANCE,
                       "min_fit_days": MIN_FIT_DAYS, "min_test_days": MIN_TEST_DAYS, "min_folds": MIN_FOLDS,
                       "min_origins_per_phase": MIN_ORIGINS_PER_PHASE},
              "symbols": {}}
    for symbol in symbols:
        archives = {}
        results = {horizon: {} for horizon in HORIZONS}
        pattern = f"{symbol}-trades-????-??-??.zip" if exact else f"{symbol}_????-??-??.csv"
        for directory in directories:
            for path in sorted(directory.glob(pattern)):
                archive_match = ARCHIVE.fullmatch(path.name) if exact else None
                if exact and (not archive_match or archive_match["symbol"] != symbol or symbol.endswith("-SWAP")):
                    raise ValueError(f"Expected an OKX spot archive filename: {path}")
                day = archive_match["day"] if archive_match else path.stem.removeprefix(symbol + "_")
                value = date.fromisoformat(day)
                if not any(fold.fit_start <= value <= fold.fit_end or fold.test_start <= value <= fold.test_end
                           for fold in folds):
                    continue
                if day in archives:
                    raise ValueError(f"Duplicate archive for {symbol} on {day}")
                ts, ticks, count = read_archive(path, symbol) if exact else read_prices(path)
                midnight = int(datetime.combine(value, time(), ARCHIVE_ZONE).timestamp() * 1_000)
                if (not len(ts) or ts[0] < midnight or ts[-1] >= midnight + 1_440 * MINUTE
                        or (not exact and bin_ms and np.any(np.diff(ts // bin_ms) <= 0))):
                    raise ValueError(f"Invalid date or execution-bin interval in {path}")
                archives[day] = {"raw_trades": count, "rows": len(ts)}
                volumes = np.vstack((np.zeros(3), np.cumsum(ticks[:, 1:4], axis=0)))
                for horizon in HORIZONS:
                    results[horizon][day] = archive_day(ts, ticks, volumes, horizon)
        output = {"archives": archives, "horizons": {}}
        result["symbols"][symbol] = output
        for horizon, data in results.items():
            rounds = {}
            predictions = []
            for fold in folds:
                details, forecast = fit_fold(data, fold, horizon)
                if forecast is not None:
                    details["scores"] = score_forecasts(**forecast)
                    predictions.append(forecast)
                rounds[fold.name] = details
            pooled = score_forecasts(**pooled_predictions(predictions)) if predictions else {}
            output["horizons"][str(horizon)] = {"folds": rounds, "pooled": pooled,
                                                "promotion": promotion(rounds, pooled, forward_fold)}
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--data-dir", type=Path, action="append", help="normalized CSV execution bins")
    mode.add_argument("--archive-dir", type=Path, action="append", help="unaggregated OKX spot execution archives")
    parser.add_argument("--symbol", action="append", required=True)
    parser.add_argument("--fold", type=parse_fold, action="append", required=True)
    parser.add_argument("--bin-ms", type=int, default=5_000, help="use 0 for unaggregated execution records")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.bin_ms < 0:
        parser.error("--bin-ms must be nonnegative")
    try:
        report = evaluate(args.archive_dir or args.data_dir, args.symbol, args.fold, args.bin_ms,
                          exact=bool(args.archive_dir))
    except ValueError as exc:
        parser.error(str(exc))
    args.output.write_text(json.dumps(report, indent=2, allow_nan=False) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
