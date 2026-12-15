#!/usr/bin/env python3
"""Historical regime-switching replay for OKX spot/perpetual data."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

MINUTE = 60_000


def load_asset(path: Path) -> dict:
    raw = json.loads(path.read_text())
    spot = {int(row[0]): float(row[4]) for row in raw["spot"]}
    swap = {int(row[0]): float(row[4]) for row in raw["swap"]}
    times = sorted(set(spot) & set(swap))
    if not times or any(b - a != MINUTE for a, b in zip(times, times[1:])):
        raise ValueError(f"{path}: incomplete one-minute spot/swap coverage")
    funding = {int(row["fundingTime"]): float(row["realizedRate"])
               for row in raw.get("funding", []) if row.get("realizedRate", "") != ""}
    return {"asset": raw["asset"], "times": times, "spot": spot, "swap": swap, "funding": funding}


def replay(data: dict, start=None, end=None, notional=1_000.0, swap_fee=0.0005,
           spot_fee=0.001, slip=0.0002, trend_factor=1.5, range_factor=1.0,
           target_pct=0.60, stop_pct=0.30, trend_max_hold=240,
           range_max_hold=120, basis_max_hold=1_440):
    times, spot, swap = data["times"], data["spot"], data["swap"]
    try:
        first = 0 if start is None else next(i for i, t in enumerate(times) if t >= start)
    except StopIteration:
        return {"asset": data["asset"], "count": 0, "net_usdt": 0.0, "mean_net_usdt": None,
                "win_rate": None, "fees_usdt": 0.0, "funding_usdt": 0.0, "slippage_usdt": 0.0,
                "max_drawdown_usdt": 0.0, "by_regime": {r: {"count": 0, "net_usdt": 0.0, "win_rate": None}
                                                            for r in ("trend", "range", "basis")},
                "ledger": []}
    try:
        last = len(times) - 1 if end is None else min(len(times) - 1, next(i for i, t in enumerate(times) if t > end) - 1)
    except StopIteration:
        last = len(times) - 1
    prices = [swap[t] for t in times]
    rows = []
    last_exit = first - 1
    for i in range(first + 70, last - 2):
        if i <= last_exit:
            continue
        ret10 = prices[i] / prices[i - 10] - 1.0
        ret30 = prices[i] / prices[i - 30] - 1.0
        history = [abs(prices[i - k * 10] / prices[i - (k + 1) * 10] - 1.0) for k in range(1, 7)]
        mean_abs10 = sum(history) / len(history)
        basis = swap[times[i]] / spot[times[i]] - 1.0
        cost_bp = (2 * swap_fee + 2 * slip) * 10_000
        # Basis leg is intentionally conservative: only positive basis and
        # positive expected carry can enter. It is normally inactive in this
        # short sample, which is preferable to inventing an edge.
        past_funding = [rate for stamp, rate in data["funding"].items() if stamp <= times[i]]
        basis_signal = basis * 10_000 > cost_bp + 5 and past_funding and past_funding[-1] > 0
        if basis_signal:
            regime, direction, hold = "basis", -1, basis_max_hold
            entry_type = "spot_long_swap_short"
        elif abs(ret10) >= trend_factor * mean_abs10 and abs(ret30) >= mean_abs10 and ret10 * ret30 > 0:
            regime, direction, hold = "trend", (1 if ret10 > 0 else -1), trend_max_hold
            entry_type = "swap_long" if direction > 0 else "swap_short"
        elif abs(ret10) >= range_factor * mean_abs10 and abs(ret30) < 1.5 * mean_abs10:
            regime, direction, hold = "range", (-1 if ret10 > 0 else 1), range_max_hold
            entry_type = "swap_long" if direction > 0 else "swap_short"
        else:
            continue
        entry = i + 1
        deadline = min(last, entry + hold)
        entry_price = swap[times[entry]]
        exit_i = deadline
        reason = "timeout"
        for j in range(entry + 1, deadline + 1):
            move = direction * (prices[j] / entry_price - 1.0)
            if move >= target_pct / 100:
                exit_i, reason = j, "take_profit"
                break
            if move <= -stop_pct / 100:
                exit_i, reason = j, "stop_loss"
                break
        exit_price = swap[times[exit_i]]
        quantity = notional / entry_price
        gross = direction * quantity * (exit_price - entry_price)
        fees = quantity * (entry_price + exit_price) * swap_fee
        friction = quantity * (entry_price + exit_price) * slip
        funding_cash = sum(-direction * quantity * swap[stamp] * rate
                           for stamp, rate in data["funding"].items()
                           if times[entry] < stamp <= times[exit_i] and stamp in swap)
        if regime == "basis":
            # A basis trade has four fills. The decision is retained for
            # statistics, but no such signal is expected in this sample.
            fees += quantity * (entry_price + exit_price) * spot_fee
            friction += quantity * (entry_price + exit_price) * slip
        net = gross + funding_cash - fees - friction
        rows.append({"signal_ms": times[i], "entry_ms": times[entry], "exit_ms": times[exit_i],
                     "regime": regime, "entry_type": entry_type, "reason": reason,
                     "net": net, "gross": gross, "funding": funding_cash,
                     "fees": fees, "slippage": friction, "hold_minutes": (exit_i - entry)})
        last_exit = exit_i
    equity = peak = drawdown = 0.0
    for row in rows:
        equity += row["net"]
        peak = max(peak, equity)
        drawdown = max(drawdown, peak - equity)
    by_regime = {}
    for regime in ("trend", "range", "basis"):
        part = [row for row in rows if row["regime"] == regime]
        by_regime[regime] = {"count": len(part), "net_usdt": sum(row["net"] for row in part),
                             "win_rate": sum(row["net"] > 0 for row in part) / len(part) if part else None}
    return {"asset": data["asset"], "count": len(rows), "net_usdt": equity,
            "mean_net_usdt": equity / len(rows) if rows else None,
            "win_rate": sum(row["net"] > 0 for row in rows) / len(rows) if rows else None,
            "fees_usdt": sum(row["fees"] for row in rows),
            "funding_usdt": sum(row["funding"] for row in rows),
            "slippage_usdt": sum(row["slippage"] for row in rows),
            "max_drawdown_usdt": drawdown, "by_regime": by_regime, "ledger": rows}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--target-pct", type=float, default=0.60,
                        help="take-profit distance in percent (default: 0.60)")
    parser.add_argument("--stop-pct", type=float, default=0.30,
                        help="stop-loss distance in percent (default: 0.30)")
    parser.add_argument("--trend-max-hold", type=int, default=240,
                        help="trend safety cap in minutes (default: 240)")
    parser.add_argument("--range-max-hold", type=int, default=120,
                        help="range safety cap in minutes (default: 120)")
    parser.add_argument("--basis-max-hold", type=int, default=1_440,
                        help="basis safety cap in minutes (default: 1440)")
    args = parser.parse_args()
    parameters = {
        "target_pct": args.target_pct,
        "stop_pct": args.stop_pct,
        "trend_max_hold": args.trend_max_hold,
        "range_max_hold": args.range_max_hold,
        "basis_max_hold": args.basis_max_hold,
    }
    reports = []
    for path in sorted(args.out.glob("*-raw.json")):
        data = load_asset(path)
        split = data["times"][0] + 4 * 24 * 60 * MINUTE
        train = replay(data, end=split, **parameters)
        test = replay(data, start=split, **parameters)
        full = replay(data, **parameters)
        reports.append({"asset": data["asset"], "coverage": [data["times"][0], data["times"][-1]],
                        "parameters": parameters,
                        "train": {k: v for k, v in train.items() if k != "ledger"},
                        "test": {k: v for k, v in test.items() if k != "ledger"},
                        "full": {k: v for k, v in full.items() if k != "ledger"}})
    (args.out / "regime-switch-replay.json").write_text(json.dumps(reports, indent=2))
    for row in reports:
        print(row["asset"], "train", round(row["train"]["net_usdt"], 2),
              "test", round(row["test"]["net_usdt"], 2), "test trades", row["test"]["count"])


if __name__ == "__main__":
    main()
