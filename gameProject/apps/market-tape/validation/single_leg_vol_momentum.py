#!/usr/bin/env python3
"""Cost-aware single-leg OKX perpetual volatility/momentum replay."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

MINUTE = 60_000


def load_asset(path: Path) -> dict:
    raw = json.loads(path.read_text())
    closes = {int(row[0]): float(row[4]) for row in raw["swap"]}
    if len(closes) != len(raw["swap"]) or any(not math.isfinite(x) or x <= 0 for x in closes.values()):
        raise ValueError(f"{path}: invalid or duplicate swap closes")
    times = sorted(closes)
    if any(b - a != MINUTE for a, b in zip(times, times[1:])):
        raise ValueError(f"{path}: expected complete one-minute coverage")
    funding = {}
    for row in raw.get("funding", []):
        if row.get("realizedRate", "") != "":
            funding[int(row["fundingTime"])] = float(row["realizedRate"])
    return {"asset": raw["asset"], "times": times, "close": closes, "funding": funding}


def replay(data: dict, signal_minutes=10, lookback_minutes=60, threshold_factor=1.5,
           hold_minutes=10, notional=1_000.0, swap_fee=0.0005, slip=0.0002,
           start=None, end=None):
    if lookback_minutes < signal_minutes or lookback_minutes % signal_minutes:
        raise ValueError("lookback_minutes must be a multiple of signal_minutes")
    step = signal_minutes
    times, close = data["times"], data["close"]
    prices = [close[t] for t in times]
    first = 0 if start is None else max(0, next(i for i, t in enumerate(times) if t >= start))
    last = len(times) - 1 if end is None else min(len(times) - 1, next(i for i, t in enumerate(times) if t > end) - 1)
    history_windows = lookback_minutes // signal_minutes
    rows = []
    last_exit = first - 1
    for i in range(first + history_windows * step + step, last - hold_minutes - 1):
        if i <= last_exit:
            continue
        signal_start = i - signal_minutes
        current_return = prices[i] / prices[signal_start] - 1.0
        history = []
        for window in range(1, history_windows + 1):
            right = i - window * step
            left = right - signal_minutes
            history.append(abs(prices[right] / prices[left] - 1.0))
        mean_abs_return = sum(history) / len(history)
        if mean_abs_return <= 0 or abs(current_return) <= threshold_factor * mean_abs_return:
            continue
        entry = i + 1
        exit_i = entry + hold_minutes
        if exit_i > last or entry >= len(times):
            continue
        entry_price, exit_price = prices[entry], prices[exit_i]
        quantity = notional / entry_price
        direction = 1 if current_return > 0 else -1
        gross = direction * quantity * (exit_price - entry_price)
        fees = quantity * (entry_price + exit_price) * swap_fee
        slippage = quantity * (entry_price + exit_price) * slip
        funding_cash = sum(-direction * quantity * close[t] * rate
                           for t, rate in data["funding"].items() if entry < t <= times[exit_i] and t in close)
        net = gross + funding_cash - fees - slippage
        rows.append({"signal_ms": times[i], "entry_ms": times[entry], "exit_ms": times[exit_i],
                     "direction": "long" if direction > 0 else "short",
                     "signal_return_bp": current_return * 10_000,
                     "mean_abs_return_bp": mean_abs_return * 10_000,
                     "threshold_factor": threshold_factor, "hold_minutes": hold_minutes,
                     "gross": gross, "funding": funding_cash, "fees": fees,
                     "slippage": slippage, "net": net})
        last_exit = exit_i
    equity = peak = drawdown = 0.0
    for row in rows:
        equity += row["net"]
        peak = max(peak, equity)
        drawdown = max(drawdown, peak - equity)
    return {"asset": data["asset"], "signal_minutes": signal_minutes,
            "lookback_minutes": lookback_minutes, "threshold_factor": threshold_factor,
            "hold_minutes": hold_minutes, "notional": notional,
            "count": len(rows), "net_usdt": equity,
            "mean_net_usdt": equity / len(rows) if rows else None,
            "win_rate": sum(row["net"] > 0 for row in rows) / len(rows) if rows else None,
            "gross_usdt": sum(row["gross"] for row in rows),
            "funding_usdt": sum(row["funding"] for row in rows),
            "fees_usdt": sum(row["fees"] for row in rows),
            "slippage_usdt": sum(row["slippage"] for row in rows),
            "max_drawdown_usdt": drawdown, "ledger": rows}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    split_reports = []
    for path in sorted(args.out.glob("*-raw.json")):
        data = load_asset(path)
        split = data["times"][0] + 4 * 24 * 60 * MINUTE
        candidates = []
        for lookback in (30, 60, 120):
            for factor in (1.0, 1.5, 2.0):
                for hold in (5, 10, 15, 30, 60):
                    train = replay(data, lookback_minutes=lookback, threshold_factor=factor,
                                   hold_minutes=hold, end=split)
                    test = replay(data, lookback_minutes=lookback, threshold_factor=factor,
                                  hold_minutes=hold, start=split)
                    candidates.append({"lookback_minutes": lookback, "threshold_factor": factor,
                                      "hold_minutes": hold,
                                      "train": {k: v for k, v in train.items() if k != "ledger"},
                                      "test": {k: v for k, v in test.items() if k != "ledger"}})
        eligible = [row for row in candidates if row["train"]["count"] >= 20]
        selected = max(eligible or candidates, key=lambda row: row["train"]["net_usdt"])
        split_reports.append({"asset": data["asset"], "coverage": [data["times"][0], data["times"][-1]],
                              "candidate_count": len(candidates), "selected_by_train": selected,
                              "positive_test_count": sum(row["test"]["net_usdt"] > 0 for row in candidates),
                              "positive_train_and_test_count": sum(row["train"]["net_usdt"] > 0 and
                                                                     row["test"]["net_usdt"] > 0
                                                                     for row in candidates)})
    (args.out / "single-leg-vol-momentum.json").write_text(json.dumps(split_reports, indent=2))
    for row in split_reports:
        choice = row["selected_by_train"]
        print(row["asset"], "selected", choice["lookback_minutes"], choice["threshold_factor"],
              choice["hold_minutes"], "train", round(choice["train"]["net_usdt"], 2),
              "test", round(choice["test"]["net_usdt"], 2), "test trades", choice["test"]["count"])


if __name__ == "__main__":
    main()
