#!/usr/bin/env python3
"""Research-only holding period and observation cadence study for the OKX NVDA paper pilot."""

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
    DAY, FEE, FEATURES, LATENCY, LOOKBACKS, MINUTE, QUANTITY, SCORE_EPSILON, SYMBOL, Book, Decision, Quote,
    crosses_hour, day_start, feature_values, fill, forecast_quality, load, load_days,
    market_session, outcomes, pnl, ridge_fit, scores, write_json,
)

HORIZONS = (5, 10, 15, 30)
CADENCES = (60, 30)
GRID_MS = 30_000
EDGE_GRID = (-5.0, -2.0, 0.0, 2.0, 5.0)
SPREAD_GRID = (2.0, 4.0, 8.0)
DIRECTIONAL_INDICES = (0, 1, 2, 3, 5)
STRESS = {"higher_fee": (LATENCY, 7.5), "slower": (10_000, FEE), "both": (10_000, 7.5)}


@dataclass(slots=True)
class Sample:
    ts: int
    day: str
    feature: tuple[float, ...]
    targets: dict[int, float | None]
    quote: Quote
    anchors: tuple[Quote, ...]


@dataclass(frozen=True, slots=True)
class Rule:
    horizon_min: int
    cadence_s: int
    intercept_bp: float
    weights: tuple[float, ...]
    min_net_bp: float
    max_spread_bp: float

    @property
    def name(self) -> str:
        return f"hold_{self.horizon_min}m_observe_{self.cadence_s}s"

    def to_dict(self) -> dict:
        return {"horizon_min": self.horizon_min, "cadence_s": self.cadence_s, "intercept_bp": self.intercept_bp,
                "weights": dict(zip(FEATURES, self.weights, strict=True)),
                "min_net_bp": self.min_net_bp, "max_spread_bp": self.max_spread_bp}


def rolling_flow(trades: dict[int, list[float]], origin: int) -> float:
    clock = origin // GRID_MS
    buckets = [trades.get(index, (0.0, 0.0)) for index in range(clock - 9, clock + 1)]
    total = sum(bucket[1] for bucket in buckets)
    return sum(bucket[0] for bucket in buckets) / total if total > 0 else 0.0


def sampling(books: dict[str, Book], trade_buckets: dict, days: list[str],
             end_ms_by_day: dict[str, int] | None = None) -> list[Sample]:
    points = []
    ends = end_ms_by_day or {}
    for day in days:
        book = books[day]
        start = day_start(day)
        end = ends.get(day, start + DAY) - max(HORIZONS) * MINUTE - max(value[0] for value in STRESS.values())
        for origin in range(start + max(LOOKBACKS), end, GRID_MS):
            quote = book.at(origin)
            anchors = tuple(book.at(origin - lookback) for lookback in LOOKBACKS)
            if quote is None or any(anchor is None for anchor in anchors):
                continue
            targets = {}
            for horizon in HORIZONS:
                later = book.at(origin + horizon * MINUTE)
                targets[horizon] = 10_000.0 * math.log(later.mid / quote.mid) if later else None
            values = feature_values(quote, anchors, rolling_flow(trade_buckets, origin))
            points.append(Sample(origin, day, values, targets, quote, anchors))
    return points


def expected(points: list[Sample], horizon: int, directional_only: bool = False) -> list[Decision]:
    return [Decision(row.ts, row.day, tuple(row.feature[index] for index in DIRECTIONAL_INDICES)
                     if directional_only else row.feature, row.targets[horizon], row.quote, row.anchors)
            for row in points]


def fit(points: list[Sample], horizon: int) -> tuple[float, tuple[float, ...], int]:
    # Fit once per horizon on the same 60-second development clock. Cadence does not refit the weights.
    train = [point for point in points if point.ts % MINUTE == 0]
    intercept, reduced, observations = ridge_fit(expected(train, horizon, directional_only=True))
    weights = [0.0] * len(FEATURES)
    for index, value in zip(DIRECTIONAL_INDICES, reduced, strict=True):
        weights[index] = float(value)
    return intercept, tuple(weights), observations


def predict(points: list[Sample], config: Rule) -> list[float]:
    return scores(expected(points, config.horizon_min), config.intercept_bp, np.array(config.weights))


def execution(books: dict[str, Book], day: str, origin: int, side: int, horizon_min: int,
              funding: set[int], latency: int, fee_bp: float) -> dict:
    entry_due = origin + latency
    exit_due = origin + horizon_min * MINUTE + latency
    outcome = {"entry_due_ms": entry_due, "exit_due_ms": exit_due}
    if crosses_hour(entry_due, exit_due) or (entry_due in funding or exit_due in funding):
        return {**outcome, "outcome": "funding_guard"}
    book = books[day]
    entry_book = book.at(entry_due)
    entry = fill(entry_book, buy=side > 0)
    if entry is None:
        return {**outcome, "outcome": "no_fill"}
    outcome.update(entry_price=entry, entry_quote_ms=entry_book.ts)
    exit_book = book.at(exit_due)
    exit_price = fill(exit_book, buy=side < 0)
    if exit_price is None:
        return {**outcome, "outcome": "missing_exit"}
    gross, fee, net = pnl(entry, exit_price, side, fee_bp)
    mid_move = exit_book.mid - entry_book.mid
    return {**outcome, "outcome": "settled", "exit_price": exit_price, "exit_quote_ms": exit_book.ts,
            "gross_usdt": gross, "fee_usdt": fee, "net_usdt": net,
            "net_bp": 10_000.0 * net / (entry * QUANTITY), "mid_direction_correct": side * mid_move > 0.0,
            "mid_unchanged": mid_move == 0.0}


def simulate(points: list[Sample], predictions: list[float], config: Rule, books: dict[str, Book],
             funding: set[int], days: list[str], latency: int = LATENCY, fee_bp: float = FEE) -> tuple[dict, list[dict]]:
    records = []
    cover = {day: {"observations": 0, "funding_eligible": 0, "qualified": 0} for day in days}
    blocked_until = 0
    for row, score in zip(points, predictions, strict=True):
        if row.ts % (config.cadence_s * 1_000) != 0:
            continue
        counts = cover[row.day]
        counts["observations"] += 1
        entry_due = row.ts + latency
        exit_due = row.ts + config.horizon_min * MINUTE + latency
        if crosses_hour(entry_due, exit_due):
            continue
        counts["funding_eligible"] += 1
        spread = row.feature[4]
        edge = abs(score) - 2 * FEE - spread
        if abs(score) <= SCORE_EPSILON or edge < config.min_net_bp or spread > config.max_spread_bp:
            continue
        counts["qualified"] += 1
        if row.ts < blocked_until:
            continue
        side = 1 if score > 0 else -1
        report = execution(books, row.day, row.ts, side, config.horizon_min, funding, latency, fee_bp)
        if report["outcome"] == "funding_guard":
            continue
        records.append({"day": row.day, "session": market_session(row.ts), "decision_ms": row.ts,
                        "horizon_min": config.horizon_min, "cadence_s": config.cadence_s, "side": side,
                        "score_bp": score, "estimated_net_bp": edge, "spread_bp": spread, **report})
        if report["outcome"] == "settled":
            blocked_until = exit_due
        elif report["outcome"] == "no_fill":
            blocked_until = entry_due
        else:
            blocked_until = day_start(row.day) + DAY
    result = outcomes(records, days)
    for day, values in result["daily"].items():
        add_coverage(values, cover[day], [item for item in records if item["day"] == day])
    add_coverage(result, {key: sum(row[key] for row in cover.values()) for key in next(iter(cover.values()))}, records)
    return result, records


def add_coverage(values: dict, counts: dict, records: list[dict]) -> None:
    done = [item for item in records if item["outcome"] == "settled"]
    changing = [item for item in done if not item["mid_unchanged"]]
    gain = [item for item in done if item["net_usdt"] > 0]
    loss = [item for item in done if item["net_usdt"] < 0]
    eligible = counts["funding_eligible"]
    values.update(counts, qualified_fraction=counts["qualified"] / eligible if eligible else 0.0,
                  triggered_fraction=values["signals"] / eligible if eligible else 0.0,
                  triggered_mid_direction_accuracy=sum(item["mid_direction_correct"] for item in changing) / len(changing)
                  if changing else None,
                  triggered_mid_moved_count=len(changing),
                  after_cost_win_rate=values["profitable"] / len(done) if done else None,
                  mean_positive_net_usdt=sum(item["net_usdt"] for item in gain) / len(gain) if gain else None,
                  mean_negative_net_usdt=sum(item["net_usdt"] for item in loss) / len(loss) if loss else None,
                  mean_positive_net_bp=sum(item["net_bp"] for item in gain) / len(gain) if gain else None,
                  mean_negative_net_bp=sum(item["net_bp"] for item in loss) / len(loss) if loss else None)


def rolled_policy(points: list[Sample], books: dict[str, Book], funding: set[int], days: list[str],
                  base: Rule) -> tuple[Rule, dict, list[dict]]:
    predictions = predict(points, base)
    trials = []
    for minimum in EDGE_GRID:
        for spread in SPREAD_GRID:
            rule = replace(base, min_net_bp=minimum, max_spread_bp=spread)
            numbers, _ = simulate(points, predictions, rule, books, funding, days)
            passes = (numbers["settled"] >= 12 and numbers["missing_exit"] == 0
                      and numbers["positive_days"] == len(days))
            trials.append((rule, {"gate": passes, **numbers}))
    feasible = [trial for trial in trials if trial[1]["settled"] >= 4] or trials
    rule, numbers = max(feasible, key=lambda trial: (selection_rank(*trial), -trial[0].max_spread_bp))
    return rule, numbers, [{"rule": rule.to_dict(), **numbers} for rule, numbers in trials]


def selection_rank(rule: Rule, numbers: dict) -> tuple:
    return (numbers["gate"], numbers["missing_exit"] == 0, numbers["net_usdt"],
            numbers["settled"], rule.min_net_bp, rule.cadence_s, -rule.horizon_min)


def evaluate(points: list[Sample], common: list[Sample], books: dict[str, Book], funding: set[int],
             days: list[str], rule: Rule) -> tuple[dict, list[dict]]:
    predictions = predict(points, rule)
    primary, ledger = simulate(points, predictions, rule, books, funding, days)
    momentum, _ = simulate(points, [row.feature[2] for row in points], rule, books, funding, days)
    stress = {name: simulate(points, predictions, rule, books, funding, days, latency, fee)[0]
              for name, (latency, fee) in STRESS.items()}
    common_scores = predict(common, rule)
    fit_metric = forecast_quality(expected(common, rule.horizon_min), common_scores)
    fit_metric["daily"] = {}
    for day in days:
        selected = [(point, score) for point, score in zip(common, common_scores, strict=True) if point.day == day]
        fit_metric["daily"][day] = forecast_quality(
            expected([row for row, _ in selected], rule.horizon_min), [score for _, score in selected])
    return {"rule": rule.to_dict(), "primary": primary, "stress": stress, "momentum_baseline": momentum,
            "no_trade_baseline": outcomes([], days), "common_60s_midpoint": fit_metric}, ledger


def common_minutes(points: list[Sample]) -> list[Sample]:
    return [point for point in points if point.ts % MINUTE == 0
            and all(target is not None for target in point.targets.values())]


def pure_hold(ledger_path: Path, books: dict[str, Book], funding: set[int], days: list[str]) -> dict:
    with ledger_path.open(newline="", encoding="utf-8") as handle:
        signals = [row for row in csv.DictReader(handle) if row["strategy"] == "frozen_candidate" and row["day"] in days]
    cases = []
    for record in signals:
        origin, side = int(record["decision_ms"]), int(record["side"])
        variants = {str(horizon): execution(books, record["day"], origin, side, horizon, funding, LATENCY, FEE)
                    for horizon in HORIZONS}
        cases.append({"day": record["day"], "decision_ms": origin, "side": side, "variants": variants})
    # Use exactly the same triggered decisions and feasible entry across all hold lengths.
    paired = [case for case in cases if all(item["outcome"] == "settled" for item in case["variants"].values())]
    metrics = {str(horizon): outcomes([{"day": item["day"], "session": market_session(item["decision_ms"]),
                                        **item["variants"][str(horizon)]} for item in paired], days) for horizon in HORIZONS}
    return {"original_v1_signals": len(signals), "all_horizons_paired": len(paired), "cases": cases,
            "paired_outcomes": metrics}


def freeze(rules: list[Rule], metrics: dict) -> tuple[Rule, str]:
    eligible = [rule for rule in rules if metrics[rule.name]["settled"] >= 4] or rules
    chosen = max(eligible, key=lambda rule: selection_rank(rule, metrics[rule.name]))
    raw = json.dumps(chosen.to_dict(), sort_keys=True).encode()
    return chosen, hashlib.sha256(raw).hexdigest()


def dump_ledger(path: Path, rows: list[dict]) -> None:
    fields = ("study", "rule", "day", "session", "decision_ms", "entry_due_ms", "entry_quote_ms", "entry_price",
              "exit_due_ms", "exit_quote_ms", "exit_price", "side", "horizon_min", "cadence_s", "score_bp",
              "estimated_net_bp", "spread_bp", "outcome", "gross_usdt", "fee_usdt", "net_usdt", "net_bp",
              "mid_direction_correct", "mid_unchanged")
    with path.open("w", encoding="utf-8", newline="") as handle:
        writer = csv.DictWriter(handle, fieldnames=fields)
        writer.writeheader()
        writer.writerows(rows)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive_root", type=Path)
    parser.add_argument("--v1-ledger", required=True, type=Path)
    parser.add_argument("--fresh-archive", type=Path)
    parser.add_argument("--fresh-days", nargs="+")
    parser.add_argument("--fresh-last-day-utc-hour", type=int, choices=range(1, 24),
                        help="Use earlier hours only when the final selected UTC date has incomplete paired archives")
    parser.add_argument("--expected-rule-sha256", help="Precommitted development digest, required for fresh evaluation")
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    if bool(args.fresh_archive) != bool(args.fresh_days):
        parser.error("--fresh-archive and --fresh-days must be supplied together")
    if args.fresh_last_day_utc_hour and not args.fresh_days:
        parser.error("--fresh-last-day-utc-hour requires --fresh-days")
    if args.fresh_days and not args.expected_rule_sha256:
        parser.error("--fresh-days requires the previously recorded --expected-rule-sha256")
    plan = json.loads((args.archive_root / "acquisition.json").read_text())["book_dates_utc"]
    if args.fresh_days and (args.fresh_days != sorted(set(args.fresh_days)) or args.fresh_days[0] <= plan["holdout"][-1]):
        parser.error("Fresh dates must be unique, strictly chronological and after the previously reviewed dates")
    args.out.mkdir(parents=True, exist_ok=True)
    books, trades, funding, coverage = load(args.archive_root, plan, GRID_MS)
    if any(stamp % (60 * MINUTE) for stamp in funding):
        raise ValueError("Observed off-hour funding requires a different accounting policy")
    funding = set(funding)
    train = sampling(books, trades, plan["train"])
    validation = sampling(books, trades, plan["validation"])
    rules = []
    selected = {}
    trials = {}
    training_sizes = {}
    for horizon in HORIZONS:
        intercept, weights, size = fit(train, horizon)
        training_sizes[str(horizon)] = size
        for cadence in CADENCES:
            base = Rule(horizon, cadence, intercept, weights, 0.0, 2.0)
            rule, numbers, attempts = rolled_policy(validation, books, funding, plan["validation"], base)
            rules.append(rule)
            selected[rule.name] = numbers
            trials[rule.name] = attempts
    chosen, digest = freeze(rules, selected)
    if args.expected_rule_sha256 and digest != args.expected_rule_sha256:
        raise ValueError(f"Frozen rule drift: expected {args.expected_rule_sha256}, derived {digest}")
    frozen = {"rule": chosen.to_dict(), "rule_sha256": digest, "selection_metrics": selected[chosen.name],
              "training_dates": plan["train"], "selection_dates": plan["validation"], "paper_research_only": True}
    if args.expected_rule_sha256:
        frozen["expected_rule_sha256"] = args.expected_rule_sha256
    write_json(args.out / "nvda_frequency_frozen.json", frozen)
    print("Development locked", chosen.name, digest, flush=True)

    reviewed = sampling(books, trades, plan["holdout"])
    common = common_minutes(reviewed)
    reviewed_results = {}
    ledger = []
    for rule in rules:
        metrics, records = evaluate(reviewed, common, books, funding, plan["holdout"], rule)
        reviewed_results[rule.name] = metrics
        ledger.extend({"study": "reviewed", "rule": rule.name, **record} for record in records)
    cadence_only = {}
    for horizon in HORIZONS:
        slower = next(rule for rule in rules if rule.horizon_min == horizon and rule.cadence_s == 60)
        faster = replace(slower, cadence_s=30)
        metrics, _ = simulate(reviewed, predict(reviewed, faster), faster, books, funding, plan["holdout"])
        cadence_only[str(horizon)] = {"controlled_rule": slower.to_dict(),
                                     "60s": reviewed_results[slower.name]["primary"], "30s": metrics}

    fresh = {"status": "not_run", "dates": [], "reason": "No later complete UTC archives supplied."}
    if args.fresh_days:
        ends = {}
        if args.fresh_last_day_utc_hour:
            last = args.fresh_days[-1]
            ends[last] = day_start(last) + args.fresh_last_day_utc_hour * 60 * MINUTE
        fresh_books, fresh_trades, settlements, fresh_coverage = load_days(args.fresh_archive, args.fresh_days, GRID_MS, ends)
        if any(stamp % (60 * MINUTE) for stamp in settlements):
            raise ValueError("Observed off-hour funding requires a different accounting policy")
        fresh_rows = sampling(fresh_books, fresh_trades, args.fresh_days, ends)
        fresh_common = common_minutes(fresh_rows)
        fresh_diagnostics = {}
        for rule in rules:
            measured, records = evaluate(fresh_rows, fresh_common, fresh_books, set(settlements), args.fresh_days, rule)
            fresh_diagnostics[rule.name] = measured
            cohort = "fresh" if rule == chosen else "fresh_diagnostic"
            ledger.extend({"study": cohort, "rule": rule.name, **record} for record in records)
        metrics = fresh_diagnostics[chosen.name]
        stats = metrics["primary"]
        forecast = metrics["common_60s_midpoint"]
        ranks = forecast["daily"]
        improved_days = sum(day.get("candidate_mae_bp", math.inf) < day.get("latest_mid_mae_bp", math.inf)
                            for day in ranks.values())
        gates = {"development_eligible": selected[chosen.name]["gate"],
                 "at_least_four_full_days": len(args.fresh_days) - len(ends) >= 4,
                 "at_least_24_settled": stats["settled"] >= 24,
                 "no_unresolved_exit": stats["missing_exit"] == 0,
                 "at_least_three_positive_days": stats["positive_days"] >= 3,
                 "beats_no_trade_and_momentum": stats["net_usdt"] > max(0, metrics["momentum_baseline"]["net_usdt"]),
                 "combined_stress_positive": metrics["stress"]["both"]["net_usdt"] > 0
                 and metrics["stress"]["both"]["missing_exit"] == 0,
                 "midpoint_beats_persistence": improved_days >= 3 and forecast.get("samples", 0) >= 240
                 and forecast.get("candidate_mae_bp", math.inf) < forecast.get("latest_mid_mae_bp", math.inf)}
        fresh = {"status": "passed" if all(gates.values()) else "failed", "dates": args.fresh_days,
                 "coverage_utc_by_day": {day: {"from_ms": day_start(day),
                                              "through_ms": ends.get(day, day_start(day) + DAY),
                                              "common_labeled_minutes": sum(item.day == day for item in fresh_common)}
                                         for day in args.fresh_days},
                 "partial_end_ms": ends, "coverage": fresh_coverage, "gates": gates,
                 "locked_rule_diagnostics": fresh_diagnostics, **metrics}

    result = {"symbol": SYMBOL, "plan_utc": plan, "coverage": coverage, "training_sizes": training_sizes,
              "assumptions": {"fee_bp_each": FEE, "latency_ms_each": LATENCY, "depth_veto": QUANTITY,
                              "quote_age_ms_max": 2_000, "funding_hour_guard": True, "one_position": True,
                              "spread_used_in_fit": False, "quote_grid_ms": 250, "event_time_archive": True,
                              "stress_keeps_base_signal_cost_gate": True},
              "frozen": frozen, "selection_trials": trials, "selection_winners": selected,
              "reviewed_common_minutes": len(common), "reviewed_results": reviewed_results,
              "cadence_only_with_frozen_60s_threshold": cadence_only,
              "pure_exit_change_on_v1_signals": pure_hold(args.v1_ledger, books, funding, plan["holdout"]),
              "fresh_locked_rule": fresh}
    write_json(args.out / "nvda_frequency_report.json", result)
    dump_ledger(args.out / "nvda_frequency_trades.csv", ledger)
    print("Exploratory review finished", len(common), "common minute points; fresh result:", fresh["status"], flush=True)


if __name__ == "__main__":
    main()
