"""Research-only, time-split tests of 15-minute directional forecasts from real trades."""
from __future__ import annotations

import argparse
import csv
from dataclasses import dataclass
from datetime import date
from glob import glob
import json
from pathlib import Path
import re

import numpy as np

MINUTE = 60_000
HORIZON = 15 * MINUTE
FEATURE_NAMES = (
    "return_1", "return_1_5", "return_5_10", "return_10_20", "return_20_30",
    "flow_1", "flow_1_5", "flow_5_15", "flow_15_30", "volume_pressure",
)
MIN_TEST_DAYS = 15


@dataclass
class Observations:
    features: np.ndarray
    scale: np.ndarray
    actual: np.ndarray
    origins: np.ndarray


def read_prices(path: Path) -> tuple[np.ndarray, np.ndarray, int]:
    result = []
    trades = 0
    with path.open(newline="", encoding="utf-8-sig") as stream:
        rows = csv.DictReader(stream)
        header = set(rows.fieldnames or ())
        compact = {"buy_notional", "sell_notional", "unknown_notional", "count"} <= header
        if not {"ts", "price"} <= header or (not compact and not {"size", "side"} <= header):
            raise ValueError(f"{path}: expected normalized trades or execution-bin CSV")
        for row in rows:
            ts = int(row["ts"])
            price = float(row["price"])
            if compact:
                buy, sell, unknown = (float(row[key]) for key in (
                    "buy_notional", "sell_notional", "unknown_notional"
                ))
                count = int(row["count"])
            else:
                notional = price * float(row["size"])
                side = row["side"].lower()
                if side not in ("1", "+1", "-1", "0", "buy", "sell", "unknown"):
                    raise ValueError(f"{path}: invalid side {side}")
                buy = notional if side in ("1", "+1", "buy") else 0.0
                sell = notional if side in ("-1", "sell") else 0.0
                unknown = notional if side in ("0", "unknown") else 0.0
                count = 1
            if ts <= 0 or price <= 0 or count <= 0 or min(buy, sell, unknown) < 0:
                raise ValueError(f"{path}: invalid execution row {rows.line_num}")
            result.append((ts, price, buy, sell, unknown))
            trades += count
    ticks = np.asarray(result, dtype=np.float64).reshape(-1, 5)
    if not np.isfinite(ticks).all() or np.any(np.diff(ticks[:, 0]) < 0):
        raise ValueError(f"{path}: execution records must be finite and chronological")
    return ticks[:, 0].astype(np.int64), ticks[:, 1:], trades


def observations(ts: np.ndarray, ticks: np.ndarray, stride_minutes: int) -> Observations:
    empty = Observations(np.empty((0, len(FEATURE_NAMES))), np.empty(0), np.empty(0), np.empty(0))
    if ts.size < 2 or ts[-1] - ts[0] < HORIZON + 30 * MINUTE:
        return empty
    # Origins are scheduled on the clock. Every feature and label uses last-as-of
    # executions, and the target is relative to the last actual price at the origin.
    clocks = np.arange((ts[0] + MINUTE - 1) // MINUTE * MINUTE, ts[-1] + 1, MINUTE)
    asof = np.searchsorted(ts, clocks, side="right") - 1
    origins = np.arange(30, clocks.size)
    origins = origins[(clocks[origins] // MINUTE) % stride_minutes == 0]
    lag_indices = origins[:, None] - np.arange(31)
    past_rows = asof[lag_indices]
    anchor_rows = past_rows[:, 0]
    target_clock = ts[anchor_rows] + HORIZON
    target_rows = np.searchsorted(ts, target_clock, side="right") - 1
    missing_tick = np.r_[0, np.cumsum(np.diff(ts) > 45_000)]
    valid = (
        (clocks[origins] - ts[anchor_rows] <= 10_000)
        & (target_clock <= ts[-1])
        & (target_rows > anchor_rows)
        & (ts[target_rows] > clocks[origins])
        & (target_clock - ts[target_rows] <= 10_000)
        & (missing_tick[target_rows] == missing_tick[past_rows[:, -1]])
    )
    origins, past_rows, target_rows = origins[valid], past_rows[valid], target_rows[valid]
    past_prices = ticks[past_rows, 0]
    price_log = np.log(past_prices)
    minute_returns = price_log[:, :-1] - price_log[:, 1:]
    scale = np.maximum(0.0002, np.sqrt(np.mean(minute_returns**2, axis=1) * 15.0))
    returns = [(price_log[:, left] - price_log[:, right]) / scale
               for left, right in ((0, 1), (1, 5), (5, 10), (10, 20), (20, 30))]
    prefix = np.vstack((np.zeros(3), np.cumsum(ticks[:, 1:4], axis=0)))
    volumes = [prefix[past_rows[:, left] + 1] - prefix[past_rows[:, right] + 1]
               for left, right in ((0, 1), (1, 5), (5, 15), (15, 30))]
    flows = [(vol[:, 0] - vol[:, 1]) / np.maximum(vol.sum(axis=1), 1e-12) for vol in volumes]
    recent = np.sum(volumes[0] + volumes[1], axis=1) / 5.0
    earlier = np.sum(volumes[2] + volumes[3], axis=1) / 25.0
    pressure = np.log(np.maximum(recent, 1e-12) / np.maximum(earlier, 1e-12))
    features = np.clip(np.column_stack((*returns, *flows, pressure)), -8, 8)
    actual = np.log(ticks[target_rows, 0]) - price_log[:, 0]
    return Observations(features, scale, actual, clocks[origins])


def fit_ridge(x: np.ndarray, y: np.ndarray, columns: int, penalty: float) -> tuple:
    selected = x[:, :columns]
    mean, std = selected.mean(axis=0), np.maximum(selected.std(axis=0), 0.001)
    z = (selected - mean) / std
    center = np.mean(np.clip(y, -5.0, 5.0))
    coefficient = np.linalg.solve(
        z.T @ z + np.eye(columns) * (x.shape[0] * penalty),
        z.T @ (np.clip(y, -5.0, 5.0) - center),
    )
    return mean, std, center, coefficient


def predict(x: np.ndarray, scale: np.ndarray, fitted: tuple) -> np.ndarray:
    mean, std, center, coefficient = fitted
    normalized = (x[:, :len(coefficient)] - mean) / std @ coefficient + center
    return np.clip(normalized, -3.0, 3.0) * scale


def fit_direction(x: np.ndarray, y: np.ndarray, columns: int, penalty: float) -> tuple:
    moved = y != 0
    if not moved.any():
        return np.zeros(columns), np.ones(columns), np.zeros(columns + 1), 0.0
    selected, y = x[moved, :columns], y[moved]
    mean, std = selected.mean(axis=0), np.maximum(selected.std(axis=0), 0.001)
    z = np.column_stack((np.ones(len(y)), (selected - mean) / std))
    side = (y > 0).astype(float)
    beta = np.zeros(columns + 1)
    regularization = np.diag([0.001, *[len(y) * penalty] * columns])
    for _ in range(16):
        probability = 1.0 / (1.0 + np.exp(-np.clip(z @ beta, -20, 20)))
        variance = probability * (1.0 - probability)
        delta = np.linalg.solve((z.T * variance) @ z + regularization,
                                z.T @ (side - probability) - regularization @ beta)
        beta += delta
        if np.max(np.abs(delta)) < 1e-7:
            break
    return mean, std, beta, float(np.median(np.abs(y)))


def predict_direction(x: np.ndarray, scale: np.ndarray, fitted: tuple) -> np.ndarray:
    mean, std, beta, move_size = fitted
    z = (x[:, :len(mean)] - mean) / std
    return np.tanh((z @ beta[1:] + beta[0]) * 0.5) * move_size * scale


def score(actual: np.ndarray, predicted: np.ndarray) -> dict:
    errors = np.abs(np.expm1(predicted) - np.expm1(actual)) * 10_000
    baseline = np.abs(np.expm1(actual)) * 10_000
    up = actual > 0
    down = actual < 0
    hit_up = np.count_nonzero(up & (predicted > 0))
    hit_down = np.count_nonzero(down & (predicted < 0))
    balanced = (hit_up / up.sum() + hit_down / down.sum()) / 2 if up.any() and down.any() else None
    return {
        "n": len(actual),
        "mae_bp": float(errors.mean()),
        "latest_price_mae_bp": float(baseline.mean()),
        "improvement_bp": float((baseline - errors).mean()),
        "balanced_accuracy": float(balanced) if balanced is not None else None,
        "actual_up": int(up.sum()),
        "actual_down": int(down.sum()),
        "predicted_up": int((predicted > 0).sum()),
        "predicted_down": int((predicted < 0).sum()),
    }


def bootstrap(actual: np.ndarray, predicted: np.ndarray, day: np.ndarray) -> dict:
    days, groups = np.unique(day, return_inverse=True)
    if days.size < 2:
        return {"gain_95_ci_bp": [None, None], "balanced_accuracy_95_ci": [None, None]}
    true = np.expm1(actual)
    gain = (np.abs(true) - np.abs(np.expm1(predicted) - true)) * 10_000
    up, down = actual > 0, actual < 0
    block = np.stack([
        np.bincount(groups, weights=metric, minlength=len(days)) for metric in
        (np.ones(day.size), gain, up, down, up & (predicted > 0), down & (predicted < 0))
    ], axis=1)
    rng = np.random.default_rng(1500)
    sampled = rng.multinomial(len(days), np.full(len(days), 1 / len(days)), size=4000) @ block
    lower, upper = np.quantile(sampled[:, 1] / sampled[:, 0], [0.025, 0.975])
    directional = sampled[(sampled[:, 2] > 0) & (sampled[:, 3] > 0)]
    if directional.size:
        balanced = (directional[:, 4] / directional[:, 2] + directional[:, 5] / directional[:, 3]) / 2
        direction_ci = np.quantile(balanced, [0.025, 0.975]).tolist()
    else:
        direction_ci = [None, None]
    return {"gain_95_ci_bp": [float(lower), float(upper)], "balanced_accuracy_95_ci": direction_ci}


def collect(args: argparse.Namespace) -> tuple[dict, list, dict]:
    intervals = {"train": [], "selection": [], "test": []}
    sources = []
    totals = {stage: {"trades": 0, "series_days": 0} for stage in intervals}
    seen = set()
    for spec in args.series:
        name, sep, pattern = spec.partition("=")
        paths = sorted(glob(pattern))
        if not sep or not name or not paths:
            raise ValueError(f"Expected a series name and matching input glob: {spec}")
        for filename in paths:
            path = Path(filename)
            match = re.search(r"(\d{4}-\d{2}-\d{2})\.csv$", path.name)
            if not match:
                raise ValueError(f"Expected a session date at end of file name: {path}")
            day = date.fromisoformat(match[1])
            if day <= args.train_through:
                stage = "train"
            elif day <= args.select_through:
                stage = "selection"
            elif args.test_from <= day <= args.test_through:
                stage = "test"
            else:
                continue
            if (name, day) in seen:
                raise ValueError(f"Duplicate series and session: {name}/{day}")
            seen.add((name, day))
            ts, ticks, count = read_prices(path)
            batch = observations(ts, ticks, 5 if stage == "train" else 15)
            totals[stage]["trades"] += count
            totals[stage]["series_days"] += 1
            sources.append({"series": name, "session": str(day), "set": stage, "underlying_trades": count,
                            "valid_origins": batch.actual.size})
            if batch.actual.size:
                intervals[stage].append((name, day.isoformat(), batch))
    return intervals, sources, totals


def combine(batches: list) -> tuple:
    if not batches:
        raise ValueError("A chronological split has no eligible observations")
    samples = [value[2] for value in batches]
    x = np.concatenate([value.features for value in samples])
    scale = np.concatenate([value.scale for value in samples])
    actual = np.concatenate([value.actual for value in samples])
    names = np.concatenate([np.full(value.actual.size, name) for name, _, value in batches])
    days = np.concatenate([np.full(value.actual.size, day) for _, day, value in batches])
    return x, scale, actual, names, days


def evaluate(args: argparse.Namespace) -> dict:
    parts, sources, totals = collect(args)
    training, train_scale, train_actual, _, _ = combine(parts["train"])
    sx, ss, actual, _, _ = combine(parts["selection"])
    tested = []
    best_rank = (True, float("inf"))
    for columns, flavor in ((5, "returns"), (len(FEATURE_NAMES), "returns_and_flow")):
        for family, fit, apply in (("ridge", fit_ridge, predict), ("direction", fit_direction, predict_direction)):
            for penalty in (0.025, 0.25):
                fitted = fit(training, train_actual / train_scale, columns, penalty)
                metrics = score(actual, apply(sx, ss, fitted))
                tested.append({"family": family, "features": flavor, "penalty": penalty, **metrics})
                meets_selection = metrics["improvement_bp"] > 0 and (metrics["balanced_accuracy"] or 0) > 0.5
                rank = (not meets_selection, metrics["mae_bp"])
                if rank < best_rank:
                    best_rank = rank
                    selected = tested[-1]
                    selected_fit = fitted
                    selected_apply = apply

    x, scale, actual, names, days = combine(parts["test"])
    predictions = selected_apply(x, scale, selected_fit)
    test = {"all": score(actual, predictions)}
    test["all"].update(bootstrap(actual, predictions, days))
    test["all"]["days"] = int(np.unique(days).size)
    per_series = {name: score(actual[names == name], predictions[names == name])
                  for name in np.unique(names)}
    for name, metrics in per_series.items():
        metrics["days"] = int(np.unique(days[names == name]).size)
    unique_days = np.unique(days)
    parts = np.array_split(unique_days, 2)
    periods = [score(actual[mask], predictions[mask]) for part in parts if part.size
               for mask in [np.isin(days, part)]]

    gain_lower = test["all"]["gain_95_ci_bp"][0]
    bal_lower = test["all"]["balanced_accuracy_95_ci"][0]
    gates = {
        "beat_latest_price_on_selection": selected["improvement_bp"] > 0,
        "gain_day_block_95_lower_above_zero": gain_lower is not None and gain_lower > 0,
        "balance_day_block_95_lower_above_half": bal_lower is not None and bal_lower > 0.5,
        "at_least_15_test_days_per_series_with_two_or_more": len(per_series) >= 2
            and all(metrics["days"] >= MIN_TEST_DAYS for metrics in per_series.values()),
        "both_test_halves_and_each_series_improve": len(periods) == 2
            and all(metrics["improvement_bp"] > 0 and (metrics["balanced_accuracy"] or 0) > 0.5
                    for metrics in [*periods, *per_series.values()]),
    }
    return {
        "horizon_minutes": 15,
        "split": {key: str(getattr(args, key)) for key in ("train_through", "select_through", "test_from", "test_through")},
        "counts": totals, "inputs": sources, "selection": tested, "chosen": selected,
        "holdout": {**test, "by_series": per_series, "chronological_halves": periods},
        "promotion_checks": gates, "promote": all(gates.values()),
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--series", action="append", required=True, help="repeat SERIES=/path/PAIR_*.csv")
    for cutoff in ("train-through", "select-through", "test-from", "test-through"):
        parser.add_argument("--" + cutoff, required=True, type=date.fromisoformat)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if not args.train_through < args.select_through < args.test_from <= args.test_through:
        parser.error("train, model selection, and holdout dates must be disjoint and chronological")
    try:
        result = evaluate(args)
        args.output.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    except (OSError, ValueError) as exception:
        parser.error(str(exception))
    print(json.dumps({"counts": result["counts"], "chosen": result["chosen"],
                      "holdout": result["holdout"], "promotion_checks": result["promotion_checks"],
                      "promote": result["promote"]}, indent=2))


if __name__ == "__main__":
    main()
