"""Compare recent price-level execution features to a quote/flow baseline."""

from __future__ import annotations

import argparse
from datetime import date, timedelta
import json
from pathlib import Path

import numpy as np
from scipy.signal import lfilter
from sklearn.linear_model import LogisticRegression
from sklearn.pipeline import make_pipeline
from sklearn.preprocessing import StandardScaler

from chip_momentum import CHIP_FEATURES, chip_features
from multi_horizon import score_gain_interval
from rolling_crypto import read_archive


SYMBOL = "ANTHROPIC-USDT-SWAP"
HORIZONS = (1, 5, 15)
HALF_LIVES = (60, 300, 1_800)
BOOK_LAGS = (1, 3, 5, 15)
WARM_SECONDS = 7_200
SPREAD_LATENCY_SECONDS = 1
DECISION_TAIL = 0.05


def load_trades(directory: Path, day: str) -> tuple[np.ndarray, np.ndarray]:
    # Execution files use UTC+8 dates. The next dated file contributes the
    # final eight UTC hours of this book day, when it has been published.
    following = str(date.fromisoformat(day) + timedelta(days=1))
    files = [directory / f"{SYMBOL}-trades-{value}.zip" for value in (day, following)]
    batches = [read_archive(path, SYMBOL) for path in files if path.exists()]
    if not files[0].exists():
        raise ValueError(f"Missing execution archive {files[0]}")
    ts, ticks = (np.concatenate(slot) for slot in zip(*(batch[:2] for batch in batches)))
    if np.any(ts[1:] < ts[:-1]):
        raise ValueError(f"Overlapping execution files for {day}")
    return ts, ticks


def decayed_flow(ts: np.ndarray, ticks: np.ndarray, reference_grid: np.ndarray) -> np.ndarray:
    first, final = reference_grid[[0, -1]]
    valid = (ts > first - 1_000) & (ts <= final)
    active = ts[valid]
    assigned = (active - first + 999) // 1_000
    delay_ms = first + assigned * 1_000 - active
    volume = ticks[valid, 1:].sum(axis=1)
    net = ticks[valid, 1] - ticks[valid, 2]
    columns = []
    for half_life in HALF_LIVES:
        second_decay = 2 ** (-1 / half_life)
        weight = np.power(second_decay, delay_ms / 1_000)
        impulses = np.bincount(assigned, weights=net * weight, minlength=len(reference_grid))
        totals = np.bincount(assigned, weights=volume * weight, minlength=len(reference_grid))
        net_state = lfilter([1], [1, -second_decay], impulses)
        volume_state = lfilter([1], [1, -second_decay], totals)
        columns.extend((net_state / np.maximum(volume_state, 1e-12), np.log1p(volume_state)))
    return np.column_stack(columns)


def observe(book_path: Path, trade_path: Path, day: str) -> tuple[dict, dict]:
    with np.load(book_path, allow_pickle=False) as archive:
        grid, bbo, bid, ask, bid_size, ask_size, ofi, segment = (
            archive[name] for name in ("ts", "bbo_ts", "bid", "ask", "bid_size", "ask_size", "ofi", "segment"))
    midnight = int(np.datetime64(day, "ms").astype("int64"))
    if not np.array_equal(grid, midnight + np.arange(86_400) * 1_000):
        raise ValueError(f"Expected all UTC seconds for {day}")
    if np.any(np.isinf(ofi)):
        raise ValueError(f"{book_path}: non-finite order flow updates")
    ts, trades = load_trades(trade_path, day)
    first_execution, past_day = np.searchsorted(ts, (midnight, midnight + 86_400_000))
    floor = max(ts[0], grid[0] - WARM_SECONDS * 1_000)
    first = int(np.searchsorted(ts, floor))
    last = int(np.searchsorted(ts, grid[-1], side="right"))
    ts, trades = ts[first:last], trades[first:last]
    if not ts.size:
        raise ValueError(f"{day}: no trades at the book clocks")
    grid_age = grid - bbo
    quote_ok = ((grid_age >= 0) & (grid_age <= 1_000) & (bid > 0) & (ask > bid)
                & (bid_size > 0) & (ask_size > 0))
    log_mid = np.log((bid + ask) * 0.5) * 10_000
    spread = np.log(ask / bid) * 10_000
    depth = bid_size + ask_size
    imbalance = (bid_size - ask_size) / depth
    lag = np.array(BOOK_LAGS)
    possible = np.arange(lag.max(), len(grid) - max(HORIZONS) - SPREAD_LATENCY_SECONDS)
    before = possible[:, None] - lag
    quote_support = (quote_ok[possible] & quote_ok[before].all(axis=1)
                     & (segment[possible, None] == segment[before]).all(axis=1))
    trade_support = ((grid[possible] - ts[0] >= WARM_SECONDS * 1_000)
                     & (grid[possible] + (max(HORIZONS) + SPREAD_LATENCY_SECONDS) * 1_000 <= ts[-1]))
    indices = possible[quote_support & trade_support]
    times = grid[indices]
    seen = np.searchsorted(ts, times, side="right") - 1
    fresh_trade = times - ts[seen] <= 2_000
    indices, times, seen = indices[fresh_trade], times[fresh_trade], seen[fresh_trade]
    past = indices[:, None] - lag

    short_moves = log_mid[indices, None] - log_mid[past]
    pressure = np.r_[0, np.cumsum(np.nan_to_num(ofi, nan=0.0))]
    short_pressure = (pressure[indices[:, None] + 1] - pressure[past + 1]) / depth[indices, None]
    long_history = np.arange(grid[0] - WARM_SECONDS * 1_000, grid[-1] + 1, 1_000)
    global_flow = decayed_flow(ts, trades, long_history)[indices + WARM_SECONDS]
    old_rows = np.searchsorted(ts, times[:, None] - np.array(HALF_LIVES) * 1_000, side="right") - 1
    trade_moves = np.log(trades[seen[:, None], 0] / trades[old_rows, 0]) * 10_000
    baseline = np.column_stack((np.clip(short_moves, -100, 100), np.clip(short_pressure, -20, 20),
                                imbalance[indices], spread[indices], np.log1p(depth[indices]),
                                grid_age[indices] / 1_000, global_flow, np.clip(trade_moves, -500, 500)))
    memory = chip_features(ts, trades, times)
    supported = np.all(np.isfinite(baseline), axis=1) & np.all(np.isfinite(memory), axis=1)
    indices, baseline, memory = indices[supported], baseline[supported], memory[supported]

    samples = {}
    for horizon in HORIZONS:
        take = indices % horizon == 0
        origin = indices[take]
        if not origin.size:
            raise ValueError(f"{day}: no aligned decision clocks for {horizon}s")
        start = origin + SPREAD_LATENCY_SECONDS
        end = start + horizon
        has_outcome = quote_ok[start] & quote_ok[end] & (segment[end] == segment[origin])
        direction = np.where(bid[end] > ask[start] + 1e-9, 1,
                             np.where(ask[end] < bid[start] - 1e-9, -1, 0))
        # Keep unavailable endpoints in test signal denominators. They never
        # enter training and cannot help a selective model appear more accurate.
        outcome = np.where(has_outcome, direction, 0)
        samples[horizon] = (baseline[take], memory[take], outcome, has_outcome)
    return samples, {"utc_executions_available": int(past_day - first_execution),
                     "first_clock_ms": int(grid[indices[0]]), "last_clock_ms": int(grid[indices[-1]])}


def build_dataset(data: dict, days: list[str], horizon: int) -> tuple:
    sample = [data[day][horizon] for day in days]
    return (*(np.concatenate(field) for field in zip(*sample)),
            np.concatenate([np.full(len(row[0]), day) for day, row in zip(days, sample)]))


def fit(training: np.ndarray, outcome: np.ndarray, known: np.ndarray):
    if len(np.unique(outcome[known])) != 3:
        raise ValueError("Training coverage does not include both directions and flat")
    predictor = make_pipeline(StandardScaler(), LogisticRegression(C=0.1, max_iter=150))
    predictor.fit(training[known], outcome[known])
    return predictor


def predict(predictor, values: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    p = predictor.predict_proba(values)
    up, down = p[:, 2], p[:, 0]
    return np.where(up >= down, 1, -1), np.maximum(up, down)


def score(mask: np.ndarray, sign: np.ndarray, labels: np.ndarray, known: np.ndarray) -> dict:
    selected = int(mask.sum())
    hits = int(np.sum(mask & (sign == labels)))
    return {"signals": selected, "eligible": len(mask), "fired_fraction": selected / len(mask),
            "hits": hits, "hit_rate": hits / selected if selected else None,
            "up_signals": int(np.sum(mask & (sign == 1))), "down_signals": int(np.sum(mask & (sign == -1))),
            "missing_endpoints": int(np.sum(mask & ~known))}


def compare(outcomes, known, days, predictions, thresholds) -> dict:
    def for_group(group: np.ndarray) -> dict:
        y, available = outcomes[group], known[group]
        baseline, base_strength = (field[group] for field in predictions[0])
        fitted, chip_strength = (field[group] for field in predictions[1])
        selected = chip_strength >= thresholds[1]
        paired_gain = (fitted[selected] == y[selected]).astype(float) - (baseline[selected] == y[selected])
        return {
            "baseline": score(base_strength >= thresholds[0], baseline, y, available),
            "chip": score(selected, fitted, y, available),
            "baseline_on_same_chip_signals": score(selected, baseline, y, available),
            "chip_probability_at_least_60pct": score(chip_strength >= 0.60, fitted, y, available),
            "paired_gain": float(paired_gain.mean()) if len(paired_gain) else None,
            "paired_gain_95_day_block_ci": score_gain_interval(paired_gain, days[group][selected]),
        }

    return {"pooled": for_group(np.ones(len(outcomes), dtype=bool)),
            "daily": {day: for_group(days == day) for day in np.unique(days)}}


def train_and_score(data, options) -> dict:
    results = {}
    for horizon in HORIZONS:
        fit_base, fit_chip, fit_y, fit_valid, _ = build_dataset(data, options.fit, horizon)
        dev_base, dev_chip, _, _, _ = build_dataset(data, options.select, horizon)
        base_model = fit(fit_base, fit_y, fit_valid)
        chip_model = fit(np.column_stack((fit_base, fit_chip)), fit_y, fit_valid)
        thresholds = [float(np.quantile(predict(model, features)[1], 1 - DECISION_TAIL))
                      for model, features in ((base_model, dev_base),
                                              (chip_model, np.column_stack((dev_base, dev_chip))))]
        horizon_report = {"training_count": int(fit_valid.sum()), "select_count": len(dev_base),
                          "development_thresholds": thresholds}
        groups = {"reserved": options.test, "supplementary": options.supplementary, "transfer": options.transfer}
        for name, dates in groups.items():
            if not dates:
                continue
            base, chip, y, valid, days = build_dataset(data, dates, horizon)
            predictions = (predict(base_model, base), predict(chip_model, np.column_stack((base, chip))))
            horizon_report[name] = compare(y, valid, days, predictions, thresholds)
        results[str(horizon)] = horizon_report
    return results


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--trades", type=Path, required=True)
    parser.add_argument("--books", type=Path, action="append", required=True)
    for period in ("fit", "select", "test"):
        parser.add_argument(f"--{period}", nargs="+", required=True)
    parser.add_argument("--supplementary", nargs="*", default=[])
    parser.add_argument("--transfer", nargs="*", default=[])
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    testing_dates = args.test + args.supplementary + args.transfer
    days = args.fit + args.select + testing_dates
    if len(days) != len(set(days)) or max(args.fit) >= min(args.select) or max(args.select) >= min(testing_dates):
        parser.error("Dates must be disjoint and selection must follow fit and precede all test dates")
    data, archives = {}, {}
    for day in sorted(days):
        filename = f"{SYMBOL}-L2orderbook-400lv-{day}.npz"
        files = [directory / filename for directory in args.books if (directory / filename).exists()]
        if len(files) != 1:
            parser.error(f"Expected one parsed book archive for {day}, found {len(files)}")
        data[day], archives[day] = observe(files[0], args.trades, day)
        print(day, " UTC sampled", {key: len(value[0]) for key, value in data[day].items()}, flush=True)
    output = {"fit_utc": args.fit, "select_utc": args.select, "test_utc": args.test,
              "supplementary_utc": args.supplementary, "transfer_utc": args.transfer,
              "entry_delay_seconds": SPREAD_LATENCY_SECONDS, "target_selection_fraction": DECISION_TAIL,
              "chip_features": list(CHIP_FEATURES), "archives": archives, "results": train_and_score(data, args)}
    args.output.write_text(json.dumps(output, indent=2, allow_nan=False) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
