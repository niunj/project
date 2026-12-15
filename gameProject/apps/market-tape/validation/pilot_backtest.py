#!/usr/bin/env python3
"""Chronological NVDA-USDT-SWAP 15-minute paper replay on official OKX archives."""

from __future__ import annotations

import argparse
from collections import defaultdict
from concurrent.futures import ProcessPoolExecutor
import csv
from dataclasses import dataclass
from datetime import date, datetime, time, timedelta, timezone
import io
import json
import math
from pathlib import Path
import re
from zoneinfo import ZoneInfo
import zipfile

import numpy as np

SYMBOL = "NVDA-USDT-SWAP"
UTC = timezone.utc
BEIJING = timezone(timedelta(hours=8))
NEW_YORK = ZoneInfo("America/New_York")
MINUTE = 60_000
HOUR = 60 * MINUTE
DAY = 24 * HOUR
HORIZON = 15 * MINUTE
CADENCE = MINUTE
MAX_AGE = 2_000
LATENCY = 5_000
FEE = 5.0
QUANTITY = 1.0
RIDGE = 20.0
FEATURES = ("ret_60s_bp", "ret_300s_bp", "ret_900s_bp", "bbo_imbalance", "spread_bp", "flow_300s")
LOOKBACKS = (MINUTE, 5 * MINUTE, HORIZON)
SCORE_EPSILON = 0.00001
EDGE_GRID = (0.0, 2.0, 5.0, 10.0, 20.0)
SPREAD_GRID = (2.0, 4.0, 8.0, 12.0)
TRADES_NAME = re.compile(rf"{SYMBOL}-trades-(\d{{4}}-\d{{2}}-\d{{2}})\.zip")
BOOK_NAME = re.compile(rf"{SYMBOL}-L2orderbook-400lv-(\d{{4}}-\d{{2}}-\d{{2}}).*\.npz")


def day_start(day: str, zone: timezone = UTC) -> int:
    return int(datetime.combine(date.fromisoformat(day), time(), zone).timestamp()) * 1_000


@dataclass(frozen=True, slots=True)
class Quote:
    ts: int
    bid: float
    ask: float
    bid_size: float
    ask_size: float

    @property
    def mid(self) -> float:
        return (self.bid + self.ask) / 2.0


class Book:
    """Causal 250ms grid whose bbo_ts records the actual last top-of-book change."""

    def __init__(self, path: Path, day: str):
        with np.load(path) as archive:
            self.clock = archive["ts"]
            self.stamps = archive["bbo_ts"]
            self.columns = tuple(archive[key] for key in ("bid", "ask", "bid_size", "ask_size"))
            self.messages = int(archive["messages"])
        start = day_start(day)
        if not np.array_equal(self.clock, np.arange(start, start + DAY, 250)):
            raise ValueError(f"{path}: expected one full UTC day on the causal 250 ms grid")
        if any(column.shape != self.clock.shape for column in (*self.columns, self.stamps)):
            raise ValueError(f"{path}: quote values and clocks have different lengths")
        if np.any(self.stamps > self.clock) or np.any((self.stamps > 0) & (self.stamps < start)):
            raise ValueError(f"{path}: BBO timestamps fall outside their causal UTC grid")

    def at(self, stamp: int) -> Quote | None:
        index = int(np.searchsorted(self.clock, stamp, side="right")) - 1
        if index < 0 or stamp > int(self.clock[-1]) + 249:
            return None
        quote_ts = int(self.stamps[index])
        bid, ask, bids, asks = (float(column[index]) for column in self.columns)
        if not 0 <= stamp - quote_ts <= MAX_AGE or not (0 < bid < ask and 0 < bids and 0 < asks):
            return None
        if not all(math.isfinite(value) for value in (bid, ask, bids, asks)):
            return None
        return Quote(quote_ts, bid, ask, bids, asks)


def read_trade_archive(path: Path, bucket_ms: int = MINUTE) -> tuple[dict, dict]:
    match = TRADES_NAME.fullmatch(path.name)
    if not match:
        raise ValueError(f"Not an official {SYMBOL} trade archive: {path}")
    day = match.group(1)
    start = day_start(day, BEIJING)
    end = start + DAY
    minutes: dict[int, list[float]] = defaultdict(lambda: [0.0, 0.0])
    trade_ids: set[str] = set()
    first = end
    last = start
    duplicates = 0
    with zipfile.ZipFile(path) as package:
        members = [entry for entry in package.namelist() if entry.lower().endswith(".csv")]
        if len(members) != 1:
            raise ValueError(f"{path}: expected one CSV member")
        with package.open(members[0]) as payload:
            reader = csv.reader(io.TextIOWrapper(payload, encoding="utf-8-sig", newline=""))
            columns = {key.strip(): index for index, key in enumerate(next(reader))}
            symbol, trade_id, side, price, quantity, stamp = (columns[key] for key in (
                "instrument_name", "trade_id", "side", "price", "size", "created_time"))
            for row in reader:
                received = int(row[stamp])  # Archives give exchange timestamps, not client arrival times.
                direction = row[side].strip()
                px, size = float(row[price]), float(row[quantity])
                notional = px * size
                if (row[symbol].strip() != SYMBOL or not start <= received < end or direction not in ("buy", "sell")
                        or px <= 0.0 or size <= 0.0 or not math.isfinite(notional)):
                    raise ValueError(f"{path}:{reader.line_num}: invalid instrument, date, price, size or side")
                key = row[trade_id].strip()
                if not key.isdecimal():
                    raise ValueError(f"{path}:{reader.line_num}: invalid trade ID")
                if key in trade_ids:
                    duplicates += 1
                    continue
                trade_ids.add(key)
                first, last = min(first, received), max(last, received)
                bucket = (received + bucket_ms - 1) // bucket_ms
                amount = minutes[bucket]
                amount[0] += notional if direction == "buy" else -notional
                amount[1] += notional
    if not trade_ids:
        raise ValueError(f"{path}: empty trade archive")
    info = {"date_utc_plus_8": day, "trades": len(trade_ids), "duplicate_ids": duplicates,
            "first_ms": first, "last_ms": last}
    return dict(minutes), info


def flow_components(minutes: dict[int, list[float]], origin: int) -> tuple[float, float]:
    minute = origin // MINUTE
    bins = [minutes.get(key, (0.0, 0.0)) for key in range(minute - 4, minute + 1)]
    return sum(item[0] for item in bins), sum(item[1] for item in bins)


def flow_at(minutes: dict[int, list[float]], origin: int) -> float:
    signed, total = flow_components(minutes, origin)
    return signed / total if total > 0.0 else 0.0


def feature_values(now: Quote, earlier: tuple[Quote, ...], flow: float) -> tuple[float, ...]:
    returns = tuple(10_000.0 * math.log(now.mid / book.mid) for book in earlier)
    return (*returns, (now.bid_size - now.ask_size) / (now.bid_size + now.ask_size),
            10_000.0 * (now.ask - now.bid) / now.mid, flow)


@dataclass(slots=True)
class Decision:
    ts: int
    day: str
    feature: tuple[float, ...]
    target_bp: float | None
    quote: Quote
    anchors: tuple[Quote, ...]


def sample_day(day: str, book: Book, minutes: dict[int, list[float]]) -> list[Decision]:
    start = day_start(day)
    observations = []
    # Each selected UTC date starts with independent warmup and ends before the latest tested exit.
    for origin in range(start + HORIZON, start + DAY - HORIZON - 2 * LATENCY, CADENCE):
        quote = book.at(origin)
        earlier = tuple(book.at(origin - lookback) for lookback in LOOKBACKS)
        if quote is None or any(item is None for item in earlier):
            continue
        target = book.at(origin + HORIZON)
        target_bp = 10_000.0 * math.log(target.mid / quote.mid) if target else None
        observations.append(Decision(origin, day, feature_values(quote, earlier, flow_at(minutes, origin)),
                                     target_bp, quote, earlier))
    return observations


def ridge_fit(observations: list[Decision]) -> tuple[float, np.ndarray, int]:
    matched = [row for row in observations if row.target_bp is not None]
    if len(matched) < 60:
        raise ValueError("Too few causally covered training observations; no profile can be frozen")
    x = np.array([row.feature for row in matched], dtype=float)
    y = np.array([row.target_bp for row in matched], dtype=float)
    mean = x.mean(axis=0)
    scale = x.std(axis=0)
    scale[scale < 1e-12] = 1.0
    centered = (x - mean) / scale
    coefficients = np.linalg.solve(centered.T @ centered + RIDGE * np.eye(x.shape[1]),
                                   centered.T @ (y - y.mean())) / scale
    return float(y.mean() - coefficients @ mean), coefficients, len(matched)


def scores(observations: list[Decision], intercept: float, weights: np.ndarray) -> list[float]:
    if not observations:
        return []
    return (np.array([row.feature for row in observations]) @ weights + intercept).tolist()


def crosses_hour(entry: int, exit: int) -> bool:
    return entry // HOUR != exit // HOUR


def market_session(stamp: int) -> str:
    local = datetime.fromtimestamp(stamp / 1_000, NEW_YORK)
    return "ny_regular" if local.weekday() < 5 and time(9, 30) <= local.time() < time(16) else "outside"


def fill(book: Quote | None, buy: bool) -> float | None:
    if book is None:
        return None
    price, size = (book.ask, book.ask_size) if buy else (book.bid, book.bid_size)
    return price if size >= QUANTITY else None


def pnl(entry: float, exit: float, side: int, fee_bp: float) -> tuple[float, float, float]:
    gross = side * (exit - entry) * QUANTITY
    fee = (entry + exit) * QUANTITY * fee_bp / 10_000.0
    return gross, fee, gross - fee


def simulate(observations: list[Decision], predictions: list[float], books: dict[str, Book],
             min_edge: float, max_spread: float, funding: list[int], latency: int = LATENCY,
             fee_bp: float = FEE) -> list[dict]:
    rows = []
    blocked_until = 0
    for row, score in zip(observations, predictions, strict=True):
        if row.ts < blocked_until:
            continue
        spread = row.feature[4]
        net_edge = abs(score) - 2 * FEE - spread
        if abs(score) <= SCORE_EPSILON or net_edge < min_edge or spread > max_spread:
            continue
        entry_due = row.ts + latency
        exit_due = row.ts + HORIZON + latency
        if crosses_hour(entry_due, exit_due):
            continue
        side = 1 if score > 0 else -1
        record = {"day": row.day, "session": market_session(row.ts), "decision_ms": row.ts,
                  "entry_due_ms": entry_due, "exit_due_ms": exit_due, "side": side,
                  "score_bp": score, "estimated_net_bp": net_edge, "spread_bp": spread}
        rows.append(record)
        book = books[row.day]
        entry_book = book.at(entry_due)
        entry = fill(entry_book, buy=side > 0)
        if entry is None:
            record["outcome"] = "no_fill"
            blocked_until = entry_due
            continue
        record.update(entry_price=entry, entry_quote_ms=entry_book.ts)
        exit_book = book.at(exit_due)
        exit_price = fill(exit_book, buy=side < 0)
        if exit_price is None:
            record["outcome"] = "missing_exit"
            blocked_until = day_start(row.day) + DAY
            continue
        if any(entry_due <= timestamp <= exit_due for timestamp in funding):
            raise ValueError("Found realized funding inside the guarded interval; update the rule")
        gross, fee, net = pnl(entry, exit_price, side, fee_bp)
        record.update(outcome="settled", exit_price=exit_price, exit_quote_ms=exit_book.ts,
                      gross_usdt=gross, fee_usdt=fee, net_usdt=net, net_bp=10_000.0 * net / (entry * QUANTITY))
        blocked_until = exit_due
    return rows


def summary(records: list[dict]) -> dict:
    closed = [row for row in records if row["outcome"] == "settled"]
    path = np.cumsum([0, *(row["net_usdt"] for row in closed)])
    net_bp = sum(row["net_bp"] for row in closed)
    return {"signals": len(records), "settled": len(closed),
            "no_fill": sum(row["outcome"] == "no_fill" for row in records),
            "missing_exit": sum(row["outcome"] == "missing_exit" for row in records),
            "profitable": sum(row["net_usdt"] > 0.0 for row in closed),
            "gross_usdt": sum(row["gross_usdt"] for row in closed),
            "fee_usdt": sum(row["fee_usdt"] for row in closed),
            "net_usdt": float(path[-1]), "net_bp_sum": net_bp,
            "mean_trade_bp": net_bp / len(closed) if closed else None,
            "realized_max_drawdown_usdt": float(np.max(np.maximum.accumulate(path) - path))}


def outcomes(records: list[dict], dates: list[str]) -> dict:
    overall = summary(records)
    daily = {day: summary([row for row in records if row["day"] == day]) for day in dates}
    sessions = {session: summary([row for row in records if row["session"] == session])
                for session in ("ny_regular", "outside")}
    return {**overall, "daily": daily, "sessions": sessions,
            "positive_days": sum(result["net_usdt"] > 0.0 for result in daily.values())}


def forecast_quality(observations: list[Decision], predictions: list[float]) -> dict:
    paired = [(row.target_bp, score) for row, score in zip(observations, predictions, strict=True)
              if row.target_bp is not None]
    if not paired:
        return {"samples": 0}
    actual, predicted = np.array(paired).T
    moved = np.abs(actual) > SCORE_EPSILON
    return {"samples": len(paired), "nonflat_samples": int(moved.sum()),
            "latest_mid_mae_bp": float(np.mean(np.abs(actual))),
            "candidate_mae_bp": float(np.mean(np.abs(predicted - actual))),
            "nonflat_direction_hit_rate": float(np.mean(np.sign(predicted[moved]) == np.sign(actual[moved])))
            if moved.any() else None,
            "latest_mid_flat_hit_rate": float(np.mean(~moved))}


def daily_forecast_quality(observations: list[Decision], predictions: list[float], days: list[str]) -> dict:
    overall = forecast_quality(observations, predictions)
    daily = {}
    for day in days:
        matched = [(row, value) for row, value in zip(observations, predictions, strict=True) if row.day == day]
        daily[day] = forecast_quality([row for row, _ in matched], [score for _, score in matched])
    improved = sum(row.get("candidate_mae_bp", math.inf) < row.get("latest_mid_mae_bp", math.inf)
                   for row in daily.values())
    released = (len(days) >= 4 and improved >= 3 and overall.get("samples", 0) >= 240
                and overall["candidate_mae_bp"] < overall["latest_mid_mae_bp"])
    return {**overall, "daily": daily, "mae_improved_days": improved, "midpoint_gate": released}


def select(validation: list[Decision], predictions: list[float], books: dict[str, Book],
           days: list[str], funding: list[int]) -> tuple[float, float, dict, list[dict]]:
    candidates = []
    for edge in EDGE_GRID:
        for spread_cap in SPREAD_GRID:
            trades = simulate(validation, predictions, books, edge, spread_cap, funding)
            performance = outcomes(trades, days)
            eligible = (performance["settled"] >= 12 and performance["missing_exit"] == 0
                        and performance["positive_days"] == len(days))
            candidates.append({"min_net_bp": edge, "max_spread_bp": spread_cap,
                               "validation_gate": eligible, **performance})
    # Preserve an auditable diagnostic rule if all candidates fail; no live-trading claim follows.
    observed = [row for row in candidates if row["settled"] >= 4] or candidates
    chosen = max(observed, key=lambda row: (row["validation_gate"], row["net_usdt"], row["settled"],
                                            row["min_net_bp"], -row["max_spread_bp"]))
    return chosen["min_net_bp"], chosen["max_spread_bp"], chosen, candidates


def load_funding(path: Path, days: list[str]) -> list[int]:
    with path.open(newline="") as stream:
        result = sorted({int(row["ts"]) for row in csv.DictReader(stream) if math.isfinite(float(row["rate"]))})
    if not result or result[0] > day_start(days[0]) or result[-1] < day_start(days[-1]) + DAY:
        raise ValueError("Funding archive does not cover the full planned study")
    return result


def load(root: Path, plan: dict, bucket_ms: int = MINUTE) -> tuple[dict, dict, list, dict]:
    days = [day for phase in ("train", "validation", "holdout") for day in plan[phase]]
    if not days or len(set(days)) != len(days) or days != sorted(days) or any(
            not plan[phase] for phase in ("train", "validation", "holdout")):
        raise ValueError("Research plan must contain disjoint strictly chronological phases")
    return load_days(root, days, bucket_ms)


def load_days(root: Path, days: list[str], bucket_ms: int = MINUTE,
              end_ms_by_day: dict[str, int] | None = None) -> tuple[dict, dict, list, dict]:
    path_by_day = {}
    for path in sorted((root / "quotes").glob("*.npz")):
        match = BOOK_NAME.fullmatch(path.name)
        if match and match.group(1) in days:
            if match.group(1) in path_by_day:
                raise ValueError(f"Multiple normalized quote archives for {match.group(1)}")
            path_by_day[match.group(1)] = path
    ends = end_ms_by_day or {}
    required_trade_days = set(days)
    for day in days:
        start = day_start(day)
        end = ends.get(day, start + DAY)
        if not start < end <= start + DAY:
            raise ValueError(f"Invalid UTC coverage end for {day}")
        if end > start + 16 * HOUR:
            required_trade_days.add((date.fromisoformat(day) + timedelta(days=1)).isoformat())
    paths = [root / "trades" / f"{SYMBOL}-trades-{day}.zip" for day in sorted(required_trade_days)]
    missing = sorted(set(days) - path_by_day.keys()) + [path.name for path in paths if not path.exists()]
    if missing:
        raise ValueError("Missing planned archives: " + ", ".join(missing))
    with ProcessPoolExecutor(max_workers=4) as workers:
        outputs = list(workers.map(read_trade_archive, paths, [bucket_ms] * len(paths)))
    minutes: dict[int, list[float]] = defaultdict(lambda: [0.0, 0.0])
    for buckets, _ in outputs:
        for stamp, values in buckets.items():
            minutes[stamp][0] += values[0]
            minutes[stamp][1] += values[1]
    books = {day: Book(path_by_day[day], day) for day in days}
    funding = load_funding(root / "funding" / f"{SYMBOL}-funding.csv", days)
    coverage = {"trade_files": [info for _, info in outputs],
                "quote_messages": {day: value.messages for day, value in books.items()},
                "funding_settlements_in_selected_days": sum(
                    any(day_start(day) <= stamp < day_start(day) + DAY for day in days) for stamp in funding)}
    return books, minutes, funding, coverage


def run(root: Path, plan: dict) -> tuple[dict, dict, list[dict]]:
    books, minutes, funding, coverage = load(root, plan)
    coverage["usable_decisions"] = {}

    def pool(phase: str) -> list[Decision]:
        observations = []
        for day in plan[phase]:
            available = sample_day(day, books[day], minutes)
            coverage["usable_decisions"][day] = len(available)
            observations.extend(available)
        return observations

    train, validation = (pool(phase) for phase in ("train", "validation"))
    intercept, weights, training_count = ridge_fit(train)
    validation_scores = scores(validation, intercept, weights)
    min_edge, max_spread, validation_result, tried = select(validation, validation_scores, books, plan["validation"], funding)
    test = pool("holdout")
    test_scores = scores(test, intercept, weights)
    test_forecast = daily_forecast_quality(test, test_scores, plan["holdout"])
    closed_replay = simulate(test, test_scores, books, min_edge, max_spread, funding)
    holdout = outcomes(closed_replay, plan["holdout"])
    baseline_trades = simulate(test, [row.feature[2] for row in test], books, min_edge, max_spread, funding)
    momentum = outcomes(baseline_trades, plan["holdout"])
    stress = {label: outcomes(simulate(test, test_scores, books, min_edge, max_spread, funding, latency, fee), plan["holdout"])
              for label, latency, fee in (("higher_fee", LATENCY, 7.5), ("slower", 10_000, FEE),
                                           ("both", 10_000, 7.5))}
    gates = {"validated_in_selection": validation_result["validation_gate"],
             "four_independent_holdout_days": len(plan["holdout"]) >= 4,
             "at_least_24_closed": holdout["settled"] >= 24,
             "no_missing_exit": holdout["missing_exit"] == 0,
             "at_least_three_positive_days": holdout["positive_days"] >= 3,
             "beat_no_trade_and_momentum": holdout["net_usdt"] > max(0.0, momentum["net_usdt"]),
             "stress_profitable_without_missing_exits": stress["both"]["net_usdt"] > 0.0 and stress["both"]["missing_exit"] == 0,
             "midpoint_beats_latest_mid": test_forecast["midpoint_gate"]}
    status = "passed" if all(gates.values()) else "failed"
    profile = {"schema": 1, "version": "nvda-ridge-v1-" + plan["holdout"][-1], "symbol": SYMBOL,
               "horizon_ms": HORIZON, "decision_ms": CADENCE, "fee_bp": FEE, "quantity": QUANTITY,
               "entry_latency_ms": LATENCY, "exit_latency_ms": LATENCY, "max_quote_age_ms": MAX_AGE,
               "guard_funding_hour": True, "min_net_bp": min_edge, "max_spread_bp": max_spread,
               "intercept_bp": intercept, "weights": dict(zip(FEATURES, weights.tolist(), strict=True)),
               "validation_status": status, "validation_count": holdout["settled"],
               "validation_net_bp": holdout["mean_trade_bp"] or 0.0}
    report = {"symbol": SYMBOL, "periods_utc": plan, "coverage": coverage, "training_rows": training_count,
              "profile": profile, "selection": validation_result, "selection_trials": tried, "holdout": holdout,
              "momentum_baseline": momentum, "no_trade_baseline": outcomes([], plan["holdout"]),
              "holdout_forecast": test_forecast, "stress": stress, "release_gates": gates}
    if test:
        report["parity_fixture"] = parity_fixture(test[0], test_scores[0], minutes)
    ledger = [{**row, "strategy": name} for name, records in (("frozen_candidate", closed_replay),
                                                              ("momentum_baseline", baseline_trades))
              for row in records]
    return profile, report, ledger


def parity_fixture(row: Decision, score: float, minutes: dict[int, list[float]]) -> dict:
    signed, total = flow_components(minutes, row.ts)
    books = []
    for age, quote in zip((0, *LOOKBACKS), (row.quote, *row.anchors), strict=True):
        books.append({"sample_ms": row.ts - age, "ts": quote.ts, "bid": quote.bid, "ask": quote.ask,
                      "bid_size": quote.bid_size, "ask_size": quote.ask_size})
    return {"origin_ms": row.ts, "books": books, "signed_notional_300s": signed, "gross_notional_300s": total,
            "features": dict(zip(FEATURES, row.feature, strict=True)), "score_bp": score}


def write_json(path: Path, value: dict) -> None:
    path.write_text(json.dumps(value, indent=2, allow_nan=False) + "\n", encoding="utf-8")


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive_root", type=Path, help="Root containing trades/, quotes/, funding/, and acquisition.json")
    parser.add_argument("--out", type=Path, required=True, help="Directory for the frozen profile, result JSON and test CSV")
    parser.add_argument("--plan", type=Path, help="Optional predeclared acquisition manifest")
    args = parser.parse_args()
    manifest = args.plan or args.archive_root / "acquisition.json"
    plan = json.loads(manifest.read_text(encoding="utf-8"))["book_dates_utc"]
    profile, report, ledger = run(args.archive_root, plan)
    args.out.mkdir(parents=True, exist_ok=True)
    write_json(args.out / "nvda_trading_pilot.json", profile)
    write_json(args.out / "nvda_backtest.json", report)
    fields = ("strategy", "day", "session", "decision_ms", "entry_due_ms", "entry_quote_ms", "entry_price", "exit_due_ms",
              "exit_quote_ms", "exit_price", "side", "score_bp", "estimated_net_bp", "spread_bp", "outcome",
              "gross_usdt", "fee_usdt", "net_usdt", "net_bp")
    with (args.out / "nvda_holdout_trades.csv").open("w", encoding="utf-8", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=fields)
        writer.writeheader()
        writer.writerows(ledger)
    print(json.dumps({"profile": profile, "holdout": report["holdout"], "release_gates": report["release_gates"]}, indent=2))


if __name__ == "__main__":
    main()
