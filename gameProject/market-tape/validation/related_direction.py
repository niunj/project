"""Test selective ANTHROPIC direction with synchronized xANT spot quotes."""

from __future__ import annotations

import argparse
import json
from pathlib import Path

import numpy as np
from scipy.signal import lfilter
from sklearn.linear_model import LogisticRegression
from sklearn.pipeline import make_pipeline
from sklearn.preprocessing import StandardScaler


GRID_MS = 250
HORIZON_MS = (1_000, 5_000)
DELAYS_MS = (250, 1_000)
FRESH_MS = 1_000
LAGS_MS = (500, 1_000, 3_000, 5_000)
REFERENCE_SECONDS = 60
SELECTION_FRACTION = 0.02


def load_book(path: Path) -> dict[str, np.ndarray]:
    with np.load(path, allow_pickle=False) as file:
        time, event, bid, ask, bid_size, ask_size, flow, segment = (
            file[key] for key in ("ts", "bbo_ts", "bid", "ask", "bid_size", "ask_size", "ofi", "segment"))
    if time.size == 0 or not np.all(np.diff(time) == GRID_MS) or np.any(np.isinf(flow)):
        raise ValueError(f"{path}: expected ordered {GRID_MS} ms samples and finite order flow")
    age = time - event
    depth = bid_size + ask_size
    ok = ((bid > 0) & (ask > bid) & np.isfinite(depth) & (bid_size > 0) & (ask_size > 0)
          & (age >= 0) & (age <= FRESH_MS))
    with np.errstate(divide="ignore", invalid="ignore"):
        return {"time": time, "bid": bid, "ask": ask, "mid": (bid + ask) * 0.5,
                "depth": depth, "imbalance": (bid_size - ask_size) / depth,
                "spread": np.log(ask / bid) * 10_000, "flow": flow, "segment": segment, "ok": ok, "age": age}


def book_features(book: dict[str, np.ndarray], index: np.ndarray, prior: np.ndarray) -> np.ndarray:
    mid = np.log(book["mid"]) * 10_000
    depth = book["depth"][index]
    changes = mid[index, None] - mid[prior]
    summed = np.r_[0.0, np.cumsum(np.nan_to_num(book["flow"], nan=0.0))]
    pressure = (summed[index[:, None] + 1] - summed[prior + 1]) / depth[:, None]
    queue = book["imbalance"]
    return np.column_stack((np.clip(changes, -50, 50), np.clip(pressure, -20, 20), queue[index],
                            queue[index, None] - queue[prior[:, :2]], book["spread"][index],
                            queue[index] * book["spread"][index], np.log1p(depth), book["age"][index] / 1_000))


def basis_innovation(perp: dict, spot: dict) -> np.ndarray:
    with np.errstate(divide="ignore", invalid="ignore"):
        basis = np.log(perp["mid"] / spot["mid"]) * 10_000
    valid = perp["ok"] & spot["ok"]
    decay = np.exp(-np.log(2.0) * GRID_MS / (REFERENCE_SECONDS * 1_000))
    total = lfilter([1], [1, -decay], np.where(valid, basis, 0.0))
    weight = lfilter([1], [1, -decay], valid.astype(float))
    return basis - total / np.maximum(weight, 1e-12)


def outcome(book: dict, origin: np.ndarray, horizon_ms: int, delay_ms: int) -> tuple[np.ndarray, ...]:
    start = origin + delay_ms // GRID_MS
    end = start + horizon_ms // GRID_MS
    known = book["ok"][start] & book["ok"][end] & (book["segment"][origin] == book["segment"][end])
    move = book["mid"][end] - book["mid"][start]
    sign = np.where(move > 1e-9, 1, np.where(move < -1e-9, -1, 0))
    clears = np.where(book["bid"][end] > book["ask"][start] + 1e-9, 1,
                      np.where(book["ask"][end] < book["bid"][start] - 1e-9, -1, 0))
    return np.where(known, sign, 0), np.where(known, clears, 0), known


def observe(perp: dict, spot: dict, horizon_ms: int) -> tuple:
    if not np.array_equal(perp["time"], spot["time"]):
        raise ValueError("Perpetual and spot book clocks differ")
    lag = np.asarray(LAGS_MS) // GRID_MS
    step = horizon_ms // GRID_MS
    history = REFERENCE_SECONDS * 1_000 // GRID_MS
    first = ((history + step - 1) // step) * step
    origin = np.arange(first, len(perp["time"]) - step - max(DELAYS_MS) // GRID_MS, step)
    before = origin[:, None] - lag
    primary_ok = (perp["ok"][origin] & perp["ok"][before].all(axis=1)
                  & (perp["segment"][origin, None] == perp["segment"][before]).all(axis=1))
    spot_ok = (spot["ok"][origin] & spot["ok"][before].all(axis=1)
               & (spot["segment"][origin, None] == spot["segment"][before]).all(axis=1))
    paired = primary_ok & spot_ok
    origin, before = origin[paired], before[paired]
    # Both candidates see the same synchronized origins. No score is imputed
    # for an unavailable spot book, even if the perpetual book was fresh.
    plain = book_features(perp, origin, before)
    external = book_features(spot, origin, before)
    gap = np.clip(basis_innovation(perp, spot)[origin], -80, 80)
    enhanced = np.column_stack((plain, external, gap))
    if not len(origin) or not np.all(np.isfinite(enhanced)):
        raise ValueError("No usable synchronized quote frame")
    return plain, enhanced, {delay: outcome(perp, origin, horizon_ms, delay) for delay in DELAYS_MS}, int(primary_ok.sum())


def group(rows, days):
    samples = [rows[day] for day in days]
    plain, extra = (np.concatenate([sample[index] for sample in samples]) for index in (0, 1))
    labels = {delay: tuple(np.concatenate(values) for values in zip(*(row[2][delay] for row in samples)))
              for delay in DELAYS_MS}
    dates = np.concatenate([np.full(len(row[0]), day) for day, row in zip(days, samples)])
    return plain, extra, labels, dates


def fit(x, labels):
    direction, _, known = labels
    if len(np.unique(direction[known])) != 3:
        raise ValueError("Expected all three direction classes on training day")
    reg = make_pipeline(StandardScaler(), LogisticRegression(C=0.1, max_iter=120))
    return reg.fit(x[known], direction[known])


def predict(model, x):
    probability = model.predict_proba(x)
    down, up = probability[:, 0], probability[:, 2]
    return np.where(up >= down, 1, -1), np.maximum(up, down)


def metrics(mask, forecast, y):
    sign, clears, available = y
    fired = int(mask.sum())
    move = mask & (sign != 0)
    hit = int(np.sum(mask & (forecast == sign)))
    cross_hit = int(np.sum(mask & (forecast == clears)))
    moved = int(move.sum())
    return {"origins": len(mask), "triggers": fired, "trigger_rate": fired / len(mask),
            "all_direction_hits": hit, "direction_hit_rate": hit / fired if fired else None,
            "move_only_direction_rate": hit / moved if moved else None,
            "spread_clear_hits": cross_hit, "spread_clear_rate": cross_hit / fired if fired else None,
            "movers": moved, "unknown_endpoints": int(np.sum(mask & ~available)),
            "up_calls": int(np.sum(mask & (forecast > 0))), "down_calls": int(np.sum(mask & (forecast < 0)))}


def evaluate(data, fit_dates, select_dates, test_dates):
    fit_base, fit_extra, fit_targets, _ = group(data, fit_dates)
    select_base, select_extra, _, _ = group(data, select_dates)
    test_base, test_extra, test_targets, day_keys = group(data, test_dates)
    base_model = fit(fit_base, fit_targets[DELAYS_MS[0]])
    extra_model = fit(fit_extra, fit_targets[DELAYS_MS[0]])
    base_cutoff = float(np.quantile(predict(base_model, select_base)[1], 1 - SELECTION_FRACTION))
    extra_cutoff = float(np.quantile(predict(extra_model, select_extra)[1], 1 - SELECTION_FRACTION))
    base_guess, base_p = predict(base_model, test_base)
    extra_guess, extra_p = predict(extra_model, test_extra)

    results = {"paired_train": len(fit_base), "paired_selection": len(select_base),
               "thresholds": {"baseline": base_cutoff, "with_xant": extra_cutoff}, "test": {}}
    chosen = extra_p >= extra_cutoff
    masks = (("baseline", base_p >= base_cutoff, base_guess), ("with_xant", chosen, extra_guess),
             ("baseline_same_xant_triggers", chosen, base_guess), ("with_xant_score_at_least_80", extra_p >= 0.80, extra_guess))
    for name, mask in [("pooled", np.ones(len(test_base), dtype=bool)),
                       *((day, day_keys == day) for day in test_dates)]:
        results["test"][name] = {delay: {
            label: metrics(fired[mask], picks[mask], tuple(target[mask] for target in test_targets[delay]))
            for label, fired, picks in masks} for delay in DELAYS_MS}
    return results


def load_side(directories: list[Path], symbol: str, day: str) -> dict:
    name = f"{symbol}-L2orderbook-400lv-{day}-{GRID_MS}ms.npz"
    paths = [folder / name for folder in directories if (folder / name).exists()]
    if len(paths) != 1:
        raise ValueError(f"Expected one archive for {name}")
    return load_book(paths[0])


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--books", type=Path, action="append", required=True)
    parser.add_argument("--fit", nargs="+", required=True)
    parser.add_argument("--select", nargs="+", required=True)
    parser.add_argument("--test", nargs="+", required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    days = args.fit + args.select + args.test
    if len(set(days)) != len(days) or max(args.fit) >= min(args.select) or max(args.select) >= min(args.test):
        parser.error("Expected disjoint, chronological training, threshold selection, and test dates")
    data = {horizon: {} for horizon in HORIZON_MS}
    for day in sorted(days):
        perp = load_side(args.books, "ANTHROPIC-USDT-SWAP", day)
        spot = load_side(args.books, "XANT-USDT", day)
        for horizon in HORIZON_MS:
            data[horizon][day] = observe(perp, spot, horizon)
        print(day, {key: (len(value[day][0]), value[day][-1]) for key, value in data.items()}, flush=True)
    result = {"fit_utc": args.fit, "selection_utc": args.select, "test_utc": args.test,
              "grid_ms": GRID_MS, "selection_fraction": SELECTION_FRACTION, "score": {}}
    for horizon, rows in data.items():
        result["score"][horizon] = evaluate(rows, args.fit, args.select, args.test)
    args.output.write_text(json.dumps(result, indent=2, allow_nan=False) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
