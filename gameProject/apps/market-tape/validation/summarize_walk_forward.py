#!/usr/bin/env python3
"""Summarize walk-forward errors and fit interval widths on development sessions."""

from __future__ import annotations

import argparse
import csv
import json
import math
import sys
from collections import defaultdict
from dataclasses import dataclass
from fnmatch import fnmatchcase
from pathlib import Path


@dataclass(frozen=True)
class Forecast:
    group: str
    horizon: int
    anchor: float
    actual: float
    mid: float
    low: float
    high: float

    def log_widths(self) -> tuple[float, float]:
        return math.log(self.mid / self.low), math.log(self.high / self.mid)

    def scale_needed(self) -> float:
        down, up = self.log_widths()
        error = math.log(self.actual / self.mid)
        width = down if error < 0 else up
        if width <= 0:
            raise ValueError(f"{self.group}: cannot calibrate a zero-width prediction band")
        return abs(error) / width

    def bounds(self, scale: float) -> tuple[float, float]:
        if scale == 1.0:
            return self.low, self.high
        down, up = self.log_widths()
        return self.mid * math.exp(-scale * down), self.mid * math.exp(scale * up)


@dataclass
class Metrics:
    count: int = 0
    absolute: float = 0.0
    square: float = 0.0
    naive_absolute: float = 0.0
    naive_square: float = 0.0
    hits: int = 0
    width: float = 0.0
    interval_score: float = 0.0

    def add(self, forecast: Forecast, scale: float, target: float) -> None:
        low, high = forecast.bounds(scale)
        bps = 10_000.0 / forecast.anchor
        difference = bps * (forecast.mid - forecast.actual)
        naive_difference = bps * (forecast.anchor - forecast.actual)
        width = bps * (high - low)
        outside = bps * max(0.0, low - forecast.actual, forecast.actual - high)
        self.count += 1
        self.absolute += abs(difference)
        self.square += difference * difference
        self.naive_absolute += abs(naive_difference)
        self.naive_square += naive_difference * naive_difference
        self.hits += low <= forecast.actual <= high
        self.width += width
        self.interval_score += width + 2.0 * outside / (1.0 - target)

    def summary(self) -> dict:
        return {
            "n": self.count,
            "mae_bp": self.absolute / self.count,
            "naive_mae_bp": self.naive_absolute / self.count,
            "rmse_bp": math.sqrt(self.square / self.count),
            "naive_rmse_bp": math.sqrt(self.naive_square / self.count),
            "coverage_pct": 100.0 * self.hits / self.count,
            "mean_width_bp": self.width / self.count,
            "winkler_bp": self.interval_score / self.count,
        }


def checked_forecast(
    group: str, horizon: int, anchor: float, actual: float, mid: float, low: float, high: float
) -> Forecast:
    prices = (anchor, actual, mid, low, high)
    if horizon <= 0 or any(not math.isfinite(price) or price <= 0 for price in prices):
        raise ValueError("expected positive horizon and finite positive prices")
    if not low <= mid <= high:
        raise ValueError("prediction bounds must enclose the point prediction")
    return Forecast(group, horizon, anchor, actual, mid, low, high)


def session_split(
    groups: set[str], development: list[str], holdout: list[str]
) -> dict[str, str]:
    if not development and not holdout:
        return dict.fromkeys(groups, "all")
    if not development or not holdout:
        raise ValueError("provide both --development and --holdout patterns")
    split: dict[str, str] = {}
    for label, patterns in (("development", development), ("holdout", holdout)):
        for pattern in patterns:
            matched = {group for group in groups if fnmatchcase(group.casefold(), pattern.casefold())}
            if not matched:
                raise ValueError(f"{label} pattern matched no sessions: {pattern}")
            for group in matched:
                if group in split and split[group] != label:
                    raise ValueError(f"session selected for both development and holdout: {group}")
                split[group] = label
    return split


def fit_scale(forecasts: list[Forecast], target: float) -> float:
    scores = sorted(forecast.scale_needed() for forecast in forecasts)
    rank = min(len(scores), math.ceil((len(scores) + 1) * target))
    return scores[rank - 1]


def make_report(
    observations: dict[str, list[Forecast]], split: dict[str, str], calibrate: list[str], target: float
) -> dict:
    by_horizon: dict[tuple[str, int], list[Forecast]] = defaultdict(list)
    for model, forecasts in observations.items():
        for forecast in forecasts:
            if forecast.group in split:
                by_horizon[model, forecast.horizon].append(forecast)

    factors: list[dict] = []
    rows: list[dict] = []
    for (model, horizon), forecasts in sorted(by_horizon.items()):
        factor = None
        if model in calibrate:
            development = [forecast for forecast in forecasts if split[forecast.group] == "development"]
            if not development:
                raise ValueError(f"{model}/{horizon}s: no development observations")
            factor = fit_scale(development, target)
            factors.append({
                "model": model, "horizon_seconds": horizon, "factor": factor, "n": len(development)
            })

        statistics: dict[tuple[str, str, str], Metrics] = defaultdict(Metrics)
        for forecast in forecasts:
            subset = split[forecast.group]
            for group in ("pooled", forecast.group):
                statistics[subset, group, "raw"].add(forecast, 1.0, target)
                if factor is not None:
                    statistics[subset, group, "calibrated"].add(forecast, factor, target)
        for (subset, group, band), metrics in sorted(statistics.items()):
            rows.append({
                "split": subset, "group": group, "model": model, "band": band,
                "horizon_seconds": horizon, **metrics.summary(),
            })

    return {
        "nominal_coverage": target,
        "development_groups": sorted(group for group, assigned in split.items() if assigned == "development"),
        "holdout_groups": sorted(group for group, assigned in split.items() if assigned == "holdout"),
        "factors": factors,
        "summaries": rows,
    }


def print_report(report: dict, pooled_only: bool) -> None:
    for split in ("development", "holdout"):
        if report[f"{split}_groups"]:
            print(f"{split}: {', '.join(report[f'{split}_groups'])}")
    for item in report["factors"]:
        print(
            f"{item['model']} {item['horizon_seconds']}s calibration factor "
            f"{item['factor']:.6f} (development N={item['n']})"
        )
    print(
        "split       session                 model          band           s     N "
        "  MAE/base bp    RMSE/base bp   cover %   width bp  Winkler bp"
    )
    for row in report["summaries"]:
        if not pooled_only or row["group"] == "pooled":
            print(
                f"{row['split']:11} {row['group']:23} {row['model']:14} {row['band']:10} "
                f"{row['horizon_seconds']:5d} {row['n']:5d} "
                f"{row['mae_bp']:6.2f}/{row['naive_mae_bp']:6.2f} "
                f"{row['rmse_bp']:6.2f}/{row['naive_rmse_bp']:6.2f} "
                f"{row['coverage_pct']:8.2f} {row['mean_width_bp']:10.2f} {row['winkler_bp']:11.2f}"
            )


def read_observations(paths: list[Path]) -> dict[str, list[Forecast]]:
    required = {"input", "day", "observation_ts", "horizon_seconds", "anchor_price", "actual_price", "matched"}
    observations: dict[str, list[Forecast]] = defaultdict(list)
    seen: set[tuple[str, int, int]] = set()
    methods: set[str] = set()
    for path in paths:
        with path.open(newline="", encoding="utf-8-sig") as source:
            reader = csv.DictReader(source)
            columns = set(reader.fieldnames or ())
            file_methods = {column.removesuffix("_mid") for column in columns if column.endswith("_mid")}
            if not required <= columns or not file_methods:
                raise ValueError(f"{path}: expected walk_forward.gd observation columns")
            for model in file_methods:
                if not {f"{model}_low", f"{model}_high"} <= columns:
                    raise ValueError(f"{path}: incomplete {model} band columns")
            if methods and file_methods != methods:
                raise ValueError(f"{path}: select the same forecast methods for every input")
            methods = file_methods
            for row in reader:
                if row["matched"] != "1":
                    continue
                group = f"{Path(row['input']).stem}/{row['day']}"
                try:
                    horizon = int(row["horizon_seconds"])
                    key = (group, horizon, int(row["observation_ts"]))
                    if key in seen:
                        raise ValueError(f"duplicate matched observation: {key}")
                    seen.add(key)
                    anchor = float(row["anchor_price"])
                    actual = float(row["actual_price"])
                    for model in methods:
                        mid, low, high = (float(row[f"{model}_{part}"]) for part in ("mid", "low", "high"))
                        observations[model].append(checked_forecast(group, horizon, anchor, actual, mid, low, high))
                except (TypeError, ValueError) as error:
                    raise ValueError(f"{path}:{reader.line_num}: {error}") from error
    if not observations:
        raise ValueError("found no matched forecast observations")
    return observations


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("observations", type=Path, nargs="+", help="matched observation CSV files from walk_forward.gd")
    parser.add_argument("--development", action="append", default=[], metavar="GLOB",
                        help='repeatable development session glob over "input-stem/YYYY-MM-DD"')
    parser.add_argument("--holdout", action="append", default=[], metavar="GLOB",
                        help="repeatable holdout session glob disjoint from development")
    parser.add_argument("--calibrate", action="append", default=[], metavar="METHOD",
                        help="fit a separate log-width multiplier per horizon for this method")
    parser.add_argument("--coverage", type=float, default=0.8, help="target interval coverage as a fraction")
    parser.add_argument("--json", action="store_true", help="emit JSON rather than a fixed-width table")
    parser.add_argument("--pooled-only", action="store_true", help="omit per-session scores")
    args = parser.parse_args()

    try:
        if not 0.0 < args.coverage < 1.0:
            raise ValueError("coverage must be strictly between 0 and 1")
        if args.calibrate and not args.development:
            raise ValueError("calibration requires development and holdout sessions")
        observations = read_observations(args.observations)
        if unknown := set(args.calibrate) - observations.keys():
            raise ValueError(f"unknown forecast method(s): {', '.join(sorted(unknown))}")
        groups = {forecast.group for forecasts in observations.values() for forecast in forecasts}
        split = session_split(groups, args.development, args.holdout)
        report = make_report(observations, split, args.calibrate, args.coverage)
    except (OSError, ValueError, OverflowError) as error:
        print(f"walk-forward summary: {error}", file=sys.stderr)
        return 2

    if args.pooled_only:
        report["summaries"] = [row for row in report["summaries"] if row["group"] == "pooled"]
    if args.json:
        print(json.dumps(report, ensure_ascii=False, indent=2))
    else:
        print_report(report, args.pooled_only)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
