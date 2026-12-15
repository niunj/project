#!/usr/bin/env python3
"""Historical BTC spot grid replay using one-minute OHLC levels."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path


def load_spot(path: Path) -> dict:
    raw = json.loads(path.read_text())
    rows = sorted((int(row[0]), float(row[1]), float(row[2]), float(row[3]), float(row[4]))
                  for row in raw["spot"])
    if not rows or any(not all(math.isfinite(value) and value > 0 for value in row[1:]) for row in rows):
        raise ValueError(f"{path}: invalid spot OHLC")
    return {"asset": raw["asset"], "rows": rows}


def replay(data: dict, grid_pct=1.0, levels_each_side=5, initial_usdt=10_000.0,
           spot_fee=0.001, slip=0.0002, reset_hours=None, start=None, end=None):
    rows = data["rows"]
    try:
        first = 0 if start is None else next(i for i, row in enumerate(rows) if row[0] >= start)
    except StopIteration:
        return {"count": 0, "net_usdt": 0.0, "ledger": []}
    try:
        last = len(rows) - 1 if end is None else min(len(rows) - 1, next(i for i, row in enumerate(rows) if row[0] > end) - 1)
    except StopIteration:
        last = len(rows) - 1
    if last <= first:
        return {"count": 0, "net_usdt": 0.0, "ledger": []}
    center = rows[first][4]
    reset_ms = int(reset_hours * 3_600_000) if reset_hours else None
    next_reset = rows[first][0] + reset_ms if reset_ms else None
    cash = initial_usdt * 0.5
    inventory = cash / center
    order_cash = initial_usdt / (2 * levels_each_side)
    fees = slippage = 0.0
    ledger = []
    previous = center
    realized = 0.0

    def grid_levels(anchor):
        down = [anchor / ((1 + grid_pct / 100) ** i) for i in range(1, levels_each_side + 1)]
        up = [anchor * ((1 + grid_pct / 100) ** i) for i in range(1, levels_each_side + 1)]
        return sorted(down), sorted(up)

    down, up = grid_levels(center)
    for index in range(first + 1, last + 1):
        ts, _open, high, low, close = rows[index]
        if next_reset and ts >= next_reset:
            center = close
            down, up = grid_levels(center)
            next_reset += reset_ms
        # Use the candle path only as an optimistic crossing detector. Within a
        # candle the exact order of high/low is unknown, so this is not an
        # executable fill replay.
        if close >= previous:
            crossed = [level for level in up if previous < level <= high]
            for level in crossed:
                quantity = order_cash / level
                if inventory + 1e-12 < quantity:
                    continue
                gross = quantity * (level - center)
                fee = quantity * level * spot_fee
                friction = quantity * level * slip
                inventory -= quantity
                cash += quantity * level - fee - friction
                fees += fee
                slippage += friction
                realized += gross - fee - friction
                ledger.append({"ts": ts, "side": "sell", "price": level,
                               "quantity": quantity, "net": gross - fee - friction})
        else:
            crossed = [level for level in reversed(down) if low <= level < previous]
            for level in crossed:
                quantity = order_cash / level
                fee = quantity * level * spot_fee
                friction = quantity * level * slip
                if cash < quantity * level + fee + friction:
                    continue
                cash -= quantity * level + fee + friction
                inventory += quantity
                fees += fee
                slippage += friction
                ledger.append({"ts": ts, "side": "buy", "price": level,
                               "quantity": quantity, "net": -(fee + friction)})
        previous = close
    final_price = rows[last][4]
    equity = cash + inventory * final_price
    curve = [initial_usdt]
    # Reconstructing full equity from the ledger is not necessary for the final
    # result; max drawdown is conservatively computed from hourly endpoints below.
    for index in range(first + 1, last + 1, 60):
        price = rows[min(index, last)][4]
        curve.append(cash + inventory * price)
    peak = curve[0]
    drawdown = 0.0
    for value in curve:
        peak = max(peak, value)
        drawdown = max(drawdown, peak - value)
    return {"asset": data["asset"], "grid_pct": grid_pct, "levels_each_side": levels_each_side,
            "initial_usdt": initial_usdt, "reset_hours": reset_hours,
            "count": len(ledger), "buy_count": sum(row["side"] == "buy" for row in ledger),
            "sell_count": sum(row["side"] == "sell" for row in ledger),
            "net_usdt": equity - initial_usdt, "final_equity_usdt": equity,
            "realized_grid_net_usdt": realized, "fees_usdt": fees,
            "slippage_usdt": slippage, "final_inventory_btc": inventory,
            "final_inventory_value_usdt": inventory * final_price,
            "max_drawdown_usdt": drawdown, "ledger": ledger}


def buy_hold(data: dict, initial_usdt=10_000.0, start=None, end=None) -> float:
    rows = data["rows"]
    first = 0 if start is None else next(i for i, row in enumerate(rows) if row[0] >= start)
    last = len(rows) - 1 if end is None else min(len(rows) - 1, next(i for i, row in enumerate(rows) if row[0] > end) - 1)
    entry, exit_price = rows[first][4], rows[last][4]
    return initial_usdt * 0.5 / entry * exit_price + initial_usdt * 0.5 - initial_usdt


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    reports = []
    for path in sorted(args.out.glob("*-raw.json")):
        data = load_spot(path)
        split = data["rows"][0][0] + 4 * 24 * 3_600_000
        candidates = []
        for grid in (0.5, 1.0, 1.5, 2.0):
            for levels in (3, 5, 10):
                for reset in (None, 24.0):
                    train = replay(data, grid, levels, reset_hours=reset, end=split)
                    test = replay(data, grid, levels, reset_hours=reset, start=split)
                    candidates.append({"grid_pct": grid, "levels_each_side": levels,
                                      "reset_hours": reset,
                                      "train": {k: v for k, v in train.items() if k != "ledger"},
                                      "test": {k: v for k, v in test.items() if k != "ledger"}})
        eligible = [row for row in candidates if row["train"]["count"] >= 5]
        selected = max(eligible or candidates, key=lambda row: row["train"]["net_usdt"])
        test_baseline = buy_hold(data, start=split)
        reports.append({"asset": data["asset"], "coverage": [data["rows"][0][0], data["rows"][-1][0]],
                        "split_ms": split, "candidate_count": len(candidates),
                        "selected_by_train": selected, "test_buy_hold_net_usdt": test_baseline,
                        "test_grid_alpha_vs_buy_hold": selected["test"]["net_usdt"] - test_baseline,
                        "candidates": candidates})
    (args.out / "spot-grid-replay.json").write_text(json.dumps(reports, indent=2))
    for report in reports:
        best = report["selected_by_train"]
        print(report["asset"], "selected", best["grid_pct"], best["levels_each_side"],
              best["reset_hours"], "train", round(best["train"]["net_usdt"], 2),
              "test", round(best["test"]["net_usdt"], 2), "buy_hold", round(report["test_buy_hold_net_usdt"], 2),
              "alpha", round(report["test_grid_alpha_vs_buy_hold"], 2))


if __name__ == "__main__":
    main()
