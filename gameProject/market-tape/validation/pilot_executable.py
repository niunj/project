#!/usr/bin/env python3
"""Evaluate 5/10 minute OKX guidance against directly executable touch-return labels."""

from __future__ import annotations

import argparse
import csv
from dataclasses import dataclass, replace
import hashlib
import json
import math
from pathlib import Path

import numpy as np

from pilot_backtest import (
    DAY, FEE, HOUR, LATENCY, MAX_AGE, MINUTE, QUANTITY, RIDGE, SYMBOL, Book, Quote, crosses_hour,
    day_start, fill, load_days, market_session, outcomes, write_json,
)
from pilot_frequency import GRID_MS, STRESS, add_coverage, execution

HORIZONS = (5, 10)
LOOKBACKS = (30_000, 60_000, 300_000, 900_000)
FEATURES = ("ret_30s_bp", "ret_60s_bp", "ret_300s_bp", "ret_900s_bp", "bbo_imbalance",
            "spread_bp", "depth_log", "flow_60s", "flow_300s")
SPREAD = FEATURES.index("spread_bp")
FLOW_MINUTES = (1, 5)
EDGE_GRID = (0.0, 2.0, 5.0, 10.0)
SPREAD_GRID = (1.0, 2.0, 4.0)
EPS = 1e-5


@dataclass(frozen=True, slots=True)
class Point:
    ts: int
    day: str
    quote: Quote
    anchors: tuple[Quote, ...]
    features: tuple[float, ...]
    flows: tuple[tuple[float, float], ...]
    targets: dict[int, tuple[float, float] | None]
    mids: dict[int, float | None]


@dataclass(frozen=True, slots=True)
class Linear:
    intercept: float
    weights: tuple[float, ...]

    def to_dict(self) -> dict:
        return {"intercept_bp": self.intercept, "weights": dict(zip(FEATURES, self.weights, strict=True))}


@dataclass(frozen=True, slots=True)
class Rule:
    horizon: int
    long: Linear
    short: Linear
    min_net: float = 0.0
    max_spread: float = 2.0

    def to_dict(self) -> dict:
        return {"horizon_ms": self.horizon * MINUTE, "decision_ms": GRID_MS, "fee_bp": FEE, "quantity": QUANTITY,
                "entry_latency_ms": LATENCY, "exit_latency_ms": LATENCY, "max_quote_age_ms": MAX_AGE,
                "guard_funding_hour": True, "min_net_bp": self.min_net, "max_spread_bp": self.max_spread,
                "model": {"long": self.long.to_dict(), "short": self.short.to_dict()}}


def flow_components(trades: dict[int, list[float]], origin: int, minutes: int) -> tuple[float, float]:
    key = origin // GRID_MS
    count = minutes * MINUTE // GRID_MS
    buckets = [trades.get(index, (0.0, 0.0)) for index in range(key - count + 1, key + 1)]
    return sum(row[0] for row in buckets), sum(row[1] for row in buckets)


def features(quote: Quote, anchors: tuple[Quote, ...], flow: tuple[tuple[float, float], ...]) -> tuple[float, ...]:
    values = tuple(10_000.0 * math.log(quote.mid / book.mid) for book in anchors)
    depth = quote.bid_size + quote.ask_size
    spread = 10_000.0 * (quote.ask - quote.bid) / quote.mid
    imbalance = (quote.bid_size - quote.ask_size) / depth
    return (*values, imbalance, spread, math.log1p(depth),
            *(signed / gross if gross > 0.0 else 0.0 for signed, gross in flow))


def samples(books: dict[str, Book], trades: dict, days: list[str],
            end_by_day: dict[str, int] | None = None) -> list[Point]:
    ends = end_by_day or {}
    points = []
    for day in days:
        book = books[day]
        start = day_start(day)
        end = ends.get(day, start + DAY) - max(HORIZONS) * MINUTE - max(value[0] for value in STRESS.values())
        for origin in range(start + max(LOOKBACKS), end, GRID_MS):
            quote = book.at(origin)
            anchors = tuple(book.at(origin - distance) for distance in LOOKBACKS)
            if quote is None or any(anchor is None for anchor in anchors):
                continue
            flows = tuple(flow_components(trades, origin, minutes) for minutes in FLOW_MINUTES)
            entry_due = origin + LATENCY
            entry = book.at(entry_due)
            targets = {}
            mids = {}
            for horizon in HORIZONS:
                later = book.at(origin + horizon * MINUTE)
                mids[horizon] = 10_000.0 * math.log(later.mid / quote.mid) if later else None
                exit_due = origin + horizon * MINUTE + LATENCY
                exit_quote = None if crosses_hour(entry_due, exit_due) else book.at(exit_due)
                targets[horizon] = paired_net_labels(entry, exit_quote)
            points.append(Point(origin, day, quote, anchors, features(quote, anchors, flows), flows, targets, mids))
    return points


def paired_net_labels(entry: Quote | None, exit_quote: Quote | None) -> tuple[float, float] | None:
    if entry is None or exit_quote is None:
        return None
    buy, short = fill(entry, buy=True), fill(entry, buy=False)
    sell, cover = fill(exit_quote, buy=False), fill(exit_quote, buy=True)
    if any(price is None for price in (buy, short, sell, cover)):
        return None
    fee = FEE / 10_000.0
    long_net = (sell - buy - fee * (buy + sell)) / buy
    short_net = (short - cover - fee * (short + cover)) / short
    return 10_000.0 * long_net, 10_000.0 * short_net


def _fit_linear(x: np.ndarray, y: np.ndarray, indices: tuple[int, ...]) -> Linear:
    relevant = x[:, indices]
    means, scale = relevant.mean(axis=0), relevant.std(axis=0)
    scale[scale < 1e-12] = 1.0
    standardized = (relevant - means) / scale
    fitted = np.linalg.solve(standardized.T @ standardized + RIDGE * np.eye(len(indices)),
                             standardized.T @ (y - y.mean())) / scale
    intercept = float(y.mean() - fitted @ means)
    weights = [0.0] * len(FEATURES)
    for index, coefficient in zip(indices, fitted, strict=True):
        weights[index] = float(coefficient)
    return Linear(intercept, tuple(weights))


def fit(points: list[Point], horizon: int) -> tuple[Rule, int]:
    eligible = [row for row in points if row.targets[horizon] is not None]
    if len(eligible) < 120:
        raise ValueError(f"{horizon} minute training has fewer than 120 paired executable targets")
    matrix = np.array([row.features for row in eligible])
    labels = np.array([row.targets[horizon] for row in eligible])
    # The sum of executable long and short returns represents round-trip cost. Let current spread
    # influence only that common cost, never the signed return component.
    cost = _fit_linear(matrix, (labels[:, 0] + labels[:, 1]) / 2.0, (SPREAD, FEATURES.index("depth_log")))
    if cost.weights[SPREAD] > 0.0:
        cost = _fit_linear(matrix, (labels[:, 0] + labels[:, 1]) / 2.0, (FEATURES.index("depth_log"),))
    directional = _fit_linear(matrix, (labels[:, 0] - labels[:, 1]) / 2.0,
                              tuple(index for index in range(len(FEATURES)) if index != SPREAD))

    def combine(sign: int) -> Linear:
        return Linear(cost.intercept + sign * directional.intercept,
                      tuple(c + sign * d for c, d in zip(cost.weights, directional.weights, strict=True)))

    return Rule(horizon, combine(1), combine(-1)), len(eligible)


def predict(points: list[Point], rule: Rule) -> list[tuple[float, float]]:
    if not points:
        return []
    matrix = np.array([point.features for point in points])
    long = matrix @ rule.long.weights + rule.long.intercept
    short = matrix @ rule.short.weights + rule.short.intercept
    return list(zip(long.tolist(), short.tolist(), strict=True))


def action(long: float, short: float, point: Point, rule: Rule) -> int:
    if (not math.isfinite(long) or not math.isfinite(short) or point.features[SPREAD] > rule.max_spread
            or min(long, short) > EPS or max(long, short) <= EPS or max(long, short) < rule.min_net):
        return 0
    if long > short:
        return 1 if point.quote.ask_size >= QUANTITY else 0
    return -1 if point.quote.bid_size >= QUANTITY else 0


def simulate(rows: list[Point], estimates: list[tuple[float, float]], rule: Rule, books: dict[str, Book],
             days: list[str], funding: set[int], latency: int = LATENCY,
             fee: float = FEE) -> tuple[dict, list[dict]]:
    ledger = []
    cover = {day: {"observations": 0, "funding_eligible": 0, "qualified": 0} for day in days}
    unavailable_until = 0
    for point, (long, short) in zip(rows, estimates, strict=True):
        counts = cover[point.day]
        counts["observations"] += 1
        entry_due = point.ts + latency
        exit_due = point.ts + rule.horizon * MINUTE + latency
        if crosses_hour(entry_due, exit_due):
            continue
        counts["funding_eligible"] += 1
        side = action(long, short, point, rule)
        if side == 0:
            continue
        counts["qualified"] += 1
        if point.ts < unavailable_until:
            continue
        done = execution(books, point.day, point.ts, side, rule.horizon, funding, latency, fee)
        if done["outcome"] == "funding_guard":
            continue
        ledger.append({"day": point.day, "session": market_session(point.ts), "horizon_min": rule.horizon,
                       "side": side, "decision_ms": point.ts, "expected_long_net_bp": long,
                       "expected_short_net_bp": short, "spread_bp": point.features[SPREAD], **done})
        if done["outcome"] == "settled":
            unavailable_until = exit_due
        elif done["outcome"] == "no_fill":
            unavailable_until = entry_due
        else:
            unavailable_until = day_start(point.day) + DAY
    summary = outcomes(ledger, days)
    for day, values in summary["daily"].items():
        add_coverage(values, cover[day], [record for record in ledger if record["day"] == day])
    total = {name: sum(counts[name] for counts in cover.values()) for name in ("observations", "funding_eligible", "qualified")}
    add_coverage(summary, total, ledger)
    return summary, ledger


def baseline(rows: list[Point]) -> list[tuple[float, float]]:
    results = []
    for point in rows:
        momentum = point.features[FEATURES.index("ret_300s_bp")]
        cost = 2.0 * FEE + point.features[SPREAD]
        results.append((momentum - cost, -momentum - cost))
    return results


def forecast_quality(rows: list[Point], estimates: list[tuple[float, float]], horizon: int) -> dict:
    mid_pairs = [(row.mids[horizon], (long - short) / 2.0) for row, (long, short) in zip(rows, estimates, strict=True)
                 if row.mids[horizon] is not None]
    executable_pairs = [(row.targets[horizon], score) for row, score in zip(rows, estimates, strict=True)
                        if row.targets[horizon] is not None]
    result = {"mid_observations": len(mid_pairs), "matched_touch_labels": len(executable_pairs)}
    if mid_pairs:
        actual, predicted = np.array(mid_pairs).T
        moved = np.abs(actual) > EPS
        result.update(mid_proxy_mae_bp=float(np.abs(predicted - actual).mean()),
                      latest_mid_mae_bp=float(np.abs(actual).mean()), nonflat_mid_observations=int(moved.sum()),
                      nonflat_direction_accuracy=float(np.mean(np.sign(predicted[moved]) == np.sign(actual[moved])))
                      if moved.any() else None)
    if executable_pairs:
        realized = np.array([labels for labels, _ in executable_pairs])
        estimates_array = np.array([score for _, score in executable_pairs])
        result.update(long_net_mae_bp=float(np.abs(realized[:, 0] - estimates_array[:, 0]).mean()),
                      short_net_mae_bp=float(np.abs(realized[:, 1] - estimates_array[:, 1]).mean()))
    return result


def select(rows: list[Point], rule: Rule, books: dict[str, Book], days: list[str],
           funding: set[int]) -> tuple[Rule, dict, list[dict]]:
    predictions = predict(rows, rule)
    table = []
    for edge in EDGE_GRID:
        for spread in SPREAD_GRID:
            policy = replace(rule, min_net=edge, max_spread=spread)
            result, _ = simulate(rows, predictions, policy, books, days, funding)
            eligible = (len(days) >= 2 and result["settled"] >= 12 and result["missing_exit"] == 0
                        and result["positive_days"] == len(days))
            table.append((policy, {"eligible": eligible, **result}))
    sample = [row for row in table if row[1]["settled"] >= 4] or table
    chosen, stats = max(sample, key=lambda row: (row[1]["eligible"], row[1]["missing_exit"] == 0,
                                                row[1]["net_usdt"], row[1]["settled"],
                                                row[0].min_net, -row[0].max_spread))
    return chosen, stats, [{"min_net_bp": policy.min_net, "max_spread_bp": policy.max_spread, **result}
                           for policy, result in table]


def evaluate(rows: list[Point], rule: Rule, books: dict[str, Book], days: list[str],
             funding: set[int]) -> tuple[dict, list[dict]]:
    predictions = predict(rows, rule)
    result, ledger = simulate(rows, predictions, rule, books, days, funding)
    momentum, _ = simulate(rows, baseline(rows), rule, books, days, funding)
    stress = {name: simulate(rows, predictions, rule, books, days, funding, latency, fee)[0]
              for name, (latency, fee) in STRESS.items()}
    diagnostics = forecast_quality(rows, predictions, rule.horizon)
    diagnostics["daily"] = {}
    for day in days:
        pairs = [(row, score) for row, score in zip(rows, predictions, strict=True) if row.day == day]
        diagnostics["daily"][day] = forecast_quality([row for row, _ in pairs],
                                                     [score for _, score in pairs], rule.horizon)
    return {"primary": result, "momentum": momentum, "no_trade": outcomes([], days),
            "stress": stress, "forecast_quality": diagnostics}, ledger


def make_parity(row: Point, config: Rule) -> dict:
    scores = predict([row], config)[0]
    quotes = [{"sample_ms": row.ts - distance, "ts": quote.ts, "bid": quote.bid, "ask": quote.ask,
               "bid_size": quote.bid_size, "ask_size": quote.ask_size}
              for distance, quote in zip((0, *LOOKBACKS), (row.quote, *row.anchors), strict=True)]
    return {"origin_ms": row.ts, "books": quotes, "features": dict(zip(FEATURES, row.features, strict=True)),
            "flow_60s": {"signed": row.flows[0][0], "gross": row.flows[0][1]},
            "flow_300s": {"signed": row.flows[1][0], "gross": row.flows[1][1]},
            "long_net_score_bp": scores[0], "short_net_score_bp": scores[1],
            "research_action": action(*scores, row, config)}


def temporal_funding(stamps: list[int]) -> set[int]:
    if any(stamp % HOUR for stamp in stamps):
        raise ValueError("Observed off-hour funding; hourly exposure guard is insufficient")
    return set(stamps)


def check_days(days: list[str]) -> bool:
    return sorted(set(days)) == days


def cohort(root: Path, days: list[str], ends: dict[str, int]) -> tuple:
    books, trades, funding, coverage = load_days(root, days, GRID_MS, ends)
    return books, samples(books, trades, days, ends), temporal_funding(funding), {
        day: {"start_ms": day_start(day), "end_ms": ends.get(day, day_start(day) + DAY)} for day in days
    }, coverage


def wilson_lower_95(accuracy: float | None, count: int) -> float | None:
    if accuracy is None or count <= 0:
        return None
    z = 1.959963984540054
    z2 = z * z
    penalty = z * math.sqrt((accuracy * (1.0 - accuracy) + z2 / (4.0 * count)) / count)
    return (accuracy + z2 / (2.0 * count) - penalty) / (1.0 + z2 / count)


def actual_profile(rule: Rule, selection: dict, metrics: dict | None, completed_days: int,
                   sample_days: int, sample_hours: int, cohort_name: str) -> tuple[dict, dict]:
    profile = rule.to_dict()
    if metrics is None:
        return {**profile, "validation_status": "sampling", "validation_count": 0, "validation_accuracy": 0.0,
                "validation_win_rate": 0.0, "validation_net_bp": 0.0, "validation_days": 0,
                "validation_sample_days": 0, "validation_sample_hours": 0,
                "validation_cohort": "", "stress_net_usdt": 0.0}, {}
    primary, stress = metrics["primary"], metrics["stress"]["both"]
    momentum = metrics["momentum"]
    accuracy, count = primary["triggered_mid_direction_accuracy"], primary["triggered_mid_moved_count"]
    lower = wilson_lower_95(accuracy, count)
    forecast = metrics["forecast_quality"]
    daily = list(forecast["daily"].values())[:completed_days]
    improvements = sum(day.get("mid_proxy_mae_bp", math.inf) < day.get("latest_mid_mae_bp", math.inf) for day in daily)
    primary["triggered_direction_wilson_lower_95"] = lower
    forecast["full_days_mid_proxy_beats_latest"] = improvements
    checks = {"development_gate": selection["eligible"],
              "at_least_four_full_primary_days": cohort_name == "primary_untouched" and completed_days >= 4,
              "at_least_24_closed": primary["settled"] >= 24,
              "all_exits_accounted": primary["missing_exit"] == 0,
              "at_least_three_positive_days": primary["positive_days"] >= 3,
              "beat_no_trade_and_momentum": primary["net_usdt"] > max(0.0, momentum["net_usdt"]),
              "joint_stress_positive_and_resolved": stress["net_usdt"] > 0.0 and stress["missing_exit"] == 0,
              "triggered_direction_95pct_lower_bound_above_half": lower is not None and lower > 0.5,
              "mid_proxy_beats_latest_mid_overall_and_most_full_days": completed_days >= 4
              and improvements > completed_days / 2
              and forecast.get("mid_proxy_mae_bp", math.inf) < forecast.get("latest_mid_mae_bp", math.inf)}
    return {**profile, "validation_status": "passed" if all(checks.values()) else "failed",
            "validation_count": primary["settled"], "validation_accuracy": primary["triggered_mid_direction_accuracy"] or 0.0,
            "validation_win_rate": primary["after_cost_win_rate"] or 0.0, "validation_net_bp": primary["mean_trade_bp"] or 0.0,
            "validation_days": completed_days, "validation_sample_days": sample_days,
            "validation_sample_hours": sample_hours, "validation_cohort": cohort_name,
            "stress_net_usdt": stress["net_usdt"]}, checks


def write_ledger(path: Path, ledger: list[dict]) -> None:
    fields = ("cohort", "day", "session", "horizon_min", "side", "decision_ms", "entry_due_ms", "entry_quote_ms",
              "entry_price", "exit_due_ms", "exit_quote_ms", "exit_price", "expected_long_net_bp",
              "expected_short_net_bp", "spread_bp", "outcome", "gross_usdt", "fee_usdt", "net_usdt",
              "net_bp", "mid_direction_correct", "mid_unchanged")
    with path.open("w", newline="", encoding="utf-8") as handle:
        writer = csv.DictWriter(handle, fieldnames=fields)
        writer.writeheader()
        writer.writerows(ledger)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("development", type=Path)
    parser.add_argument("--train-days", required=True, nargs="+")
    parser.add_argument("--select-days", required=True, nargs="+")
    parser.add_argument("--development-end-hour-utc", type=int, choices=range(1, 24))
    parser.add_argument("--fresh-root", type=Path)
    parser.add_argument("--fresh-days", nargs="+")
    parser.add_argument("--fresh-last-day-hour-utc", type=int, choices=range(1, 24))
    parser.add_argument("--robust-root", type=Path)
    parser.add_argument("--robust-days", nargs="+")
    parser.add_argument("--robust-end-hour-utc", type=int, choices=range(1, 24))
    parser.add_argument("--review-root", type=Path)
    parser.add_argument("--review-days", nargs="+")
    parser.add_argument("--review-end-hour-utc", type=int, choices=range(1, 24))
    parser.add_argument("--expected-rule-sha256")
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    development_days = args.train_days + args.select_days
    if not check_days(development_days):
        parser.error("Training and selection dates must be disjoint and chronological")
    for prefix in ("fresh", "robust", "review"):
        dates = getattr(args, prefix + "_days")
        root = getattr(args, prefix + "_root")
        if bool(dates) != bool(root):
            parser.error(f"--{prefix}-days and --{prefix}-root are required together")
        if dates and (not args.expected_rule_sha256 or not check_days(dates) or dates[0] <= development_days[-1]):
            parser.error(f"{prefix} dates must follow development and use a precommitted --expected-rule-sha256")
    if set(args.robust_days or []) & set(args.fresh_days or []):
        parser.error("Robustness and primary untouched dates must be disjoint")
    if args.fresh_days and args.fresh_days[0] < "2026-12-08":
        parser.error("Primary data starts after previously explored December 1–7")
    if args.robust_days and args.robust_days[-1] >= "2026-12-01":
        parser.error("November robustness may not include previously explored December archive dates")
    if args.fresh_last_day_hour_utc and not args.fresh_days:
        parser.error("Partial coverage requires an explicit final fresh date")

    dev_hour = args.development_end_hour_utc or 24
    dev_ends = {day: day_start(day) + dev_hour * HOUR for day in development_days}
    books, trades, stamps, coverage = load_days(args.development, development_days, GRID_MS, dev_ends)
    funding = temporal_funding(stamps)
    train = samples(books, trades, args.train_days, dev_ends)
    selection = samples(books, trades, args.select_days, dev_ends)
    rules = {}
    selection_metrics = {}
    training_sizes = {}
    trials = {}
    for horizon in HORIZONS:
        initial, size = fit(train, horizon)
        policy, metrics, table = select(selection, initial, books, args.select_days, funding)
        rules[str(horizon)], selection_metrics[str(horizon)], training_sizes[str(horizon)], trials[str(horizon)] = (
            policy, metrics, size, table
        )
    digest = hashlib.sha256(json.dumps({key: value.to_dict() for key, value in rules.items()},
                                      sort_keys=True).encode()).hexdigest()
    if args.expected_rule_sha256 and args.expected_rule_sha256 != digest:
        raise ValueError(f"Frozen rules drifted: expected {args.expected_rule_sha256}, got {digest}")
    args.out.mkdir(parents=True, exist_ok=True)
    write_json(args.out / "nvda_executable_frozen.json", {
        "rule_sha256": digest, "profiles": {key: rule.to_dict() for key, rule in rules.items()},
        "training_dates": args.train_days, "selection_dates": args.select_days, "training_paired_targets": training_sizes,
        "selection_metrics": selection_metrics, "development_end_hour_utc": dev_hour,
    })
    print("Locked both horizons before external evaluation:", digest, flush=True)
    cohorts = {}
    ledger = []
    parity = {}
    for name, root, days, hour, last_only in (
        ("primary_untouched", args.fresh_root, args.fresh_days, args.fresh_last_day_hour_utc, True),
        ("november_robustness", args.robust_root, args.robust_days, args.robust_end_hour_utc, False),
        ("previously_reviewed", args.review_root, args.review_days, args.review_end_hour_utc, False),
    ):
        if not days:
            continue
        shortened = (days[-1:] if last_only else days) if hour else []
        ends = {day: day_start(day) + hour * HOUR for day in shortened}
        data, points, settlements, bounds, source = cohort(root, days, ends)
        evaluated = {}
        for key, rule in rules.items():
            result, records = evaluate(points, rule, data, days, settlements)
            evaluated[key] = result
            ledger.extend({"cohort": name, **row} for row in records)
            matched = next((row for row in points if row.targets[rule.horizon] is not None), None)
            if matched and key not in parity:
                parity[key] = make_parity(matched, rule)
        cohorts[name] = {"dates": days, "utc_intervals": bounds, "source": source,
                         "full_days": len(days) - len(ends), "results": evaluated}

    profile_cohort = next((name for name in ("primary_untouched", "november_robustness") if name in cohorts), "")
    primary = cohorts.get(profile_cohort, {})
    sample_hours = sum((item["end_ms"] - item["start_ms"]) // HOUR
                       for item in primary.get("utc_intervals", {}).values())
    profiles = {}
    gates = {}
    for key, rule in rules.items():
        profiles[key], gates[key] = actual_profile(rule, selection_metrics[key], primary.get("results", {}).get(key),
                                                  primary.get("full_days", 0), len(primary.get("dates", [])),
                                                  sample_hours, profile_cohort)
        if key not in parity and selection:
            parity[key] = make_parity(selection[0], rule)
    version = f"nvda-direct-touch-v1-{digest[:12]}"
    profile = {"schema": 1, "kind": "executable_touch_net", "symbol": SYMBOL, "version": version,
               "features": list(FEATURES), "profiles": profiles, "profile_sha256": digest}
    report = {"profile": profile, "training_dates": args.train_days, "selection_dates": args.select_days,
              "development_end_hour_utc": dev_hour,
              "training_paired_targets": training_sizes, "development_coverage": coverage, "selection": selection_metrics,
              "selection_trials": trials, "cohorts": cohorts, "gates": gates, "parity_fixtures": parity,
              "assumptions": {"gross_fee_bp_each": FEE, "touch_quantity": QUANTITY, "arrival_proxy": "exchange timestamps",
                              "fee_and_spread_already_in_targets": True, "score_is_probability": False,
                              "conditional_labels_require_all_four_touches": True,
                              "stress_preserves_frozen_signals": True, "first_day_warmup_ms": max(LOOKBACKS)}}
    write_json(args.out / "nvda_executable_pilot.json", profile)
    write_json(args.out / "nvda_executable_report.json", report)
    write_ledger(args.out / "nvda_executable_trades.csv", ledger)
    print(json.dumps({key: profiles[key]["validation_status"] for key in profiles}), flush=True)


if __name__ == "__main__":
    main()
