#!/usr/bin/env python3
"""Replay OKX daily execution archives with trade-by-trade exits.

The public OKX daily archives contain executions, not historical order-book
snapshots.  Signals are sampled on the last execution of each minute, while
entries, take-profits and stop-losses are checked against every later trade.
This is more realistic than close-only OHLC replay, but it is still not a
full queue/quote simulator.
"""
from __future__ import annotations

import argparse
import csv
import json
import math
import re
import zipfile
from pathlib import Path

import numpy as np

MINUTE = 60_000
DAY = 24 * 60 * MINUTE
ARCHIVE_RE = re.compile(r"(?P<asset>[A-Z0-9]+)-USDT-SWAP-trades-(?P<day>\d{4}-\d{2}-\d{2})\.zip")


def load_archive(path: Path, contract_value: float) -> dict[str, np.ndarray]:
    """Read one OKX execution archive and return chronologically sorted arrays."""
    match = ARCHIVE_RE.fullmatch(path.name)
    if not match:
        raise ValueError(f"unexpected archive name: {path.name}")
    with zipfile.ZipFile(path) as archive:
        names = [name for name in archive.namelist() if name.lower().endswith(".csv")]
        if len(names) != 1:
            raise ValueError(f"{path}: expected one CSV member")
        with archive.open(names[0]) as source:
            text = (line.decode("utf-8-sig") for line in source)
            rows = csv.reader(text)
            header = [name.split("/", 1)[0].strip().lower() for name in next(rows)]
            required = {"created_time", "trade_id", "price", "size", "side", "instrument_name"}
            if not required <= set(header):
                raise ValueError(f"{path}: missing {sorted(required - set(header))}")
            index = {name: header.index(name) for name in required}
            values = []
            for row in rows:
                if len(row) != len(header) or row[index["instrument_name"]] != match.group("asset") + "-USDT-SWAP":
                    raise ValueError(f"{path}: malformed or unexpected instrument row")
                stamp = int(row[index["created_time"]])
                trade_id = int(row[index["trade_id"]])
                price = float(row[index["price"]])
                size = float(row[index["size"]])
                if stamp <= 0 or trade_id <= 0 or price <= 0 or size <= 0:
                    raise ValueError(f"{path}: invalid execution")
                values.append((stamp, trade_id, price, size * contract_value, row[index["side"]].strip().lower()))
    values.sort(key=lambda item: (item[0], item[1]))
    if not values:
        raise ValueError(f"{path}: no executions")
    return {
        "ts": np.asarray([row[0] for row in values], dtype=np.int64),
        "id": np.asarray([row[1] for row in values], dtype=np.int64),
        "price": np.asarray([row[2] for row in values], dtype=np.float64),
        "base_size": np.asarray([row[3] for row in values], dtype=np.float64),
        "side": np.asarray([row[4] for row in values], dtype=object),
        "day": np.asarray([match.group("day")] * len(values), dtype=object),
    }


def merge_archives(paths: list[Path], contract_value: float) -> dict[str, np.ndarray]:
    parts = [load_archive(path, contract_value) for path in sorted(paths)]
    keys = ("ts", "id", "price", "base_size", "side", "day")
    merged = {key: np.concatenate([part[key] for part in parts]) for key in keys}
    order = np.lexsort((merged["id"], merged["ts"]))
    return {key: value[order] for key, value in merged.items()}


def _minute_series(ts: np.ndarray, prices: np.ndarray) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    keys = ts // MINUTE
    end = np.r_[np.flatnonzero(np.diff(keys)) + 1, len(keys)]
    starts = np.r_[0, end[:-1]]
    minute_keys = keys[end - 1]
    close_indices = end - 1
    return minute_keys, ts[close_indices], prices[close_indices]


def _funding_events(path: Path | None) -> dict[int, float]:
    if path is None or not path.exists():
        return {}
    raw = json.loads(path.read_text())
    return {int(row["fundingTime"]): float(row["realizedRate"])
            for row in raw.get("funding", []) if row.get("realizedRate", "") != ""}


def replay(data: dict, start_ts: int | None = None, end_ts: int | None = None,
           target_pct: float = 0.60, stop_pct: float = 0.30,
           trend_factor: float = 1.5, range_factor: float = 1.0,
           trend_max_hold: int = 240, range_max_hold: int = 120,
           notional: float = 1_000.0, fee: float = 0.0005,
           slip: float = 0.0002) -> dict:
    ts, prices = data["ts"], data["price"]
    first = 0 if start_ts is None else int(np.searchsorted(ts, start_ts, side="left"))
    last = len(ts) - 1 if end_ts is None else int(np.searchsorted(ts, end_ts, side="right") - 1)
    if first >= len(ts) or last <= first:
        return {"asset": data["asset"], "count": 0, "net_usdt": 0.0,
                "win_rate": None, "fees_usdt": 0.0, "slippage_usdt": 0.0,
                "funding_usdt": 0.0, "by_regime": {}, "ledger": []}

    minute_keys, close_ts, close_prices = _minute_series(ts, prices)
    first_min = int(np.searchsorted(close_ts, ts[first], side="left"))
    last_min = int(np.searchsorted(close_ts, ts[last], side="right") - 1)
    signal_events: list[tuple[int, str, int, int]] = []
    key_to_min = {int(key): i for i, key in enumerate(minute_keys)}
    for m in range(max(first_min, 70), min(last_min, len(close_prices) - 1)):
        key = int(minute_keys[m])
        needed = [key - 10, key - 30] + [key - k * 10 for k in range(1, 8)]
        if any(value not in key_to_min for value in needed):
            continue
        ret10 = close_prices[m] / close_prices[key_to_min[key - 10]] - 1.0
        ret30 = close_prices[m] / close_prices[key_to_min[key - 30]] - 1.0
        history = [abs(close_prices[key_to_min[key - k * 10]] /
                       close_prices[key_to_min[key - (k + 1) * 10]] - 1.0)
                   for k in range(1, 7)]
        mean_abs10 = sum(history) / len(history)
        if mean_abs10 <= 0:
            continue
        if abs(ret10) >= trend_factor * mean_abs10 and abs(ret30) >= mean_abs10 and ret10 * ret30 > 0:
            regime, direction, hold = "trend", (1 if ret10 > 0 else -1), trend_max_hold
        elif abs(ret10) >= range_factor * mean_abs10 and abs(ret30) < 1.5 * mean_abs10:
            regime, direction, hold = "range", (-1 if ret10 > 0 else 1), range_max_hold
        else:
            continue
        entry = int(np.searchsorted(ts, close_ts[m], side="right"))
        if entry <= first or entry > last:
            continue
        signal_events.append((entry, regime, direction, hold))

    rows = []
    event_cursor = 0
    position = None
    for index in range(first, last + 1):
        price = float(prices[index])
        if position is not None and index > position["entry_index"]:
            move = position["direction"] * (price / position["entry_price"] - 1.0)
            if move >= target_pct / 100:
                position["exit_index"], position["reason"] = index, "take_profit"
            elif move <= -stop_pct / 100:
                position["exit_index"], position["reason"] = index, "stop_loss"
            elif ts[index] - ts[position["entry_index"]] >= position["hold"] * MINUTE:
                position["exit_index"], position["reason"] = index, "timeout"
            if position.get("exit_index") is not None:
                rows.append(_settle(position, data.get("funding", {}), ts, prices, notional, fee, slip))
                position = None
                continue
        while event_cursor < len(signal_events) and signal_events[event_cursor][0] < index:
            event_cursor += 1
        if position is None and event_cursor < len(signal_events) and signal_events[event_cursor][0] == index:
            _, regime, direction, hold = signal_events[event_cursor]
            position = {"entry_index": index, "entry_price": price, "direction": direction,
                        "hold": hold, "regime": regime, "exit_index": None, "reason": ""}
            event_cursor += 1
    if position is not None:
        position["exit_index"], position["reason"] = last, "end_of_sample"
        rows.append(_settle(position, data.get("funding", {}), ts, prices, notional, fee, slip))

    equity = sum(row["net"] for row in rows)
    by_regime = {}
    for regime in ("trend", "range"):
        part = [row for row in rows if row["regime"] == regime]
        by_regime[regime] = {"count": len(part), "net_usdt": sum(row["net"] for row in part),
                             "win_rate": sum(row["net"] > 0 for row in part) / len(part) if part else None}
    return {"asset": data["asset"], "count": len(rows), "net_usdt": equity,
            "mean_net_usdt": equity / len(rows) if rows else None,
            "win_rate": sum(row["net"] > 0 for row in rows) / len(rows) if rows else None,
            "fees_usdt": sum(row["fees"] for row in rows),
            "slippage_usdt": sum(row["slippage"] for row in rows),
            "funding_usdt": sum(row["funding"] for row in rows),
            "by_regime": by_regime, "ledger": rows}


def _settle(position: dict, funding: dict[int, float], ts: np.ndarray, prices: np.ndarray,
            notional: float, fee: float, slip: float) -> dict:
    entry_i, exit_i = position["entry_index"], position["exit_index"]
    entry, exit_price = position["entry_price"], float(prices[exit_i])
    quantity = notional / entry
    gross = position["direction"] * quantity * (exit_price - entry)
    fees = quantity * (entry + exit_price) * fee
    slippage = quantity * (entry + exit_price) * slip
    funding_cash = sum(-position["direction"] * quantity * prices[np.searchsorted(ts, stamp, side="right") - 1] * rate
                       for stamp, rate in funding.items()
                       if ts[entry_i] < stamp <= ts[exit_i] and stamp <= ts[-1])
    return {"entry_ms": int(ts[entry_i]), "exit_ms": int(ts[exit_i]), "regime": position["regime"],
            "reason": position["reason"], "direction": position["direction"], "net": gross + funding_cash - fees - slippage,
            "gross": gross, "fees": fees, "slippage": slippage, "funding": funding_cash,
            "hold_minutes": (int(ts[exit_i]) - int(ts[entry_i])) / MINUTE}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive-dir", type=Path, required=True)
    parser.add_argument("--funding-dir", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--assets", nargs="+", default=["BTC", "ETH", "SOL", "ETC", "XRP", "DOGE"])
    parser.add_argument("--target-pct", type=float, default=0.60)
    parser.add_argument("--stop-pct", type=float, default=0.30)
    parser.add_argument("--trend-max-hold", type=int, default=240)
    parser.add_argument("--range-max-hold", type=int, default=120)
    args = parser.parse_args()
    contract_values = {"BTC": 0.01, "ETH": 0.1, "SOL": 1.0, "ETC": 10.0, "XRP": 100.0, "DOGE": 1000.0}
    reports = []
    for asset in args.assets:
        paths = sorted(args.archive_dir.glob(f"{asset}-USDT-SWAP-trades-*.zip"))
        if len(paths) < 3:
            raise SystemExit(f"{asset}: need at least three daily archives, found {len(paths)}")
        data = merge_archives(paths[:3], contract_values[asset])
        data["asset"] = asset
        if args.funding_dir:
            data["funding"] = _funding_events(args.funding_dir / f"{asset}-raw.json")
        split = int(data["ts"][0] + 2 * DAY)
        train = replay(data, end_ts=split - 1, target_pct=args.target_pct, stop_pct=args.stop_pct,
                       trend_max_hold=args.trend_max_hold, range_max_hold=args.range_max_hold)
        test = replay(data, start_ts=split, target_pct=args.target_pct, stop_pct=args.stop_pct,
                      trend_max_hold=args.trend_max_hold, range_max_hold=args.range_max_hold)
        reports.append({"asset": asset, "coverage": [int(data["ts"][0]), int(data["ts"][-1])],
                        "raw_trades": int(len(data["ts"])),
                        "parameters": {"target_pct": args.target_pct, "stop_pct": args.stop_pct,
                                       "trend_max_hold": args.trend_max_hold, "range_max_hold": args.range_max_hold},
                        "train": {key: value for key, value in train.items() if key != "ledger"},
                        "test": {key: value for key, value in test.items() if key != "ledger"}})
        print(asset, "raw trades", len(data["ts"]), "train", round(train["net_usdt"], 2),
              "test", round(test["net_usdt"], 2), "test trades", test["count"])
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "tick-trade-replay.json").write_text(json.dumps(reports, indent=2))


if __name__ == "__main__":
    main()
