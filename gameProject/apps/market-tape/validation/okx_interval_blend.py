"""Check a fixed 50/50 OKX spot interval blend on raw trade archives.

The exploratory comparisons reuse research dates. The two final blocks use
the same October factors and were set aside before evaluating the blend.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ProcessPoolExecutor
import csv
from dataclasses import dataclass
from datetime import date, datetime, time, timedelta
import hashlib
import json
import math
from pathlib import Path
from zipfile import ZipFile

import numpy as np

from multi_horizon import COVERAGE, HORIZONS, MIN_PER_MINUTE_VARIANCE, interval_losses, score_gain_interval
from normalize_okx_direction import ARCHIVE_ZONE


MINUTE_MS = 60_000
DAY_MS = 24 * 60 * MINUTE_MS
SYMBOLS = ("BTC-USDT", "ETH-USDT")
OCTOBER = ("2026-10-01", "2026-10-31")
EXPLORATORY = (
    (("2026-06-01", "2026-06-30"), ("2026-09-21", "2026-09-27")),
    (OCTOBER, ("2026-11-09", "2026-11-15")),
    (("2026-11-22", "2026-11-28"), ("2026-11-30", "2026-12-06")),
)
RESERVED = (("2026-11-01", "2026-11-07"), ("2026-11-16", "2026-11-21"))


@dataclass
class Observations:
    generic: np.ndarray
    minute_scale: np.ndarray
    actual: np.ndarray


def archive_days(period: tuple[str, str]) -> list[str]:
    start, end = map(date.fromisoformat, period)
    return [(start + timedelta(days=offset)).isoformat() for offset in range((end - start).days + 1)]


def read_executions(path: Path, day: str) -> tuple[np.ndarray, np.ndarray, np.ndarray]:
    with ZipFile(path) as archive:
        members = [name for name in archive.namelist() if name.lower().endswith(".csv")]
        if len(members) != 1:
            raise ValueError(f"{path}: expected one CSV member")
        with archive.open(members[0]) as source:
            header = next(csv.reader([source.readline().decode("utf-8-sig").strip()]))
            fields = [name.split("/", 1)[0].strip().lower() for name in header]
            columns = tuple(fields.index(key) for key in ("created_time", "price", "size", "trade_id"))
            rows = np.loadtxt(source, delimiter=",", usecols=columns, quotechar='"', ndmin=1,
                              dtype=[("ts", np.int64), ("price", np.float64),
                                     ("size", np.float64), ("id", np.int64)])
    first_ms = archive_midnight(day)
    if (not rows.size or np.any((rows["ts"] < first_ms) | (rows["ts"] >= first_ms + DAY_MS))
            or not np.all(np.isfinite(rows["price"] * rows["size"])
                          & (rows["price"] > 0) & (rows["size"] > 0))):
        raise ValueError(f"{path}: invalid execution data")
    order = np.lexsort((rows["id"], rows["ts"]))
    return rows["ts"][order], rows["price"][order], rows["size"][order]


def archive_midnight(day: str) -> int:
    return int(datetime.combine(date.fromisoformat(day), time(), ARCHIVE_ZONE).timestamp()) * 1_000


def generic_sigma(ts: np.ndarray, price: np.ndarray, size: np.ndarray, index: int,
                  segment_start: np.ndarray) -> float:
    """Trade-only equivalent of Godot's pre-existing calibrated band scale."""
    anchor = ts[index]
    first = max(int(np.searchsorted(ts, anchor - 360_000)), int(segment_start[index]))
    if index - first + 1 < 16 or anchor - ts[first] < 45_000:
        return math.nan
    trade = slice(first, index + 1)
    trade_ts, trade_price, trade_size = ts[trade], price[trade], size[trade]
    bucket = (trade_ts - trade_ts[0]) // 5_000
    starts = np.r_[0, np.flatnonzero(np.diff(bucket)) + 1]
    ends = np.r_[starts[1:] - 1, index - first]
    bucket, bucket_ts = bucket[starts], trade_ts[ends]
    vwap = np.add.reduceat(trade_price * trade_size, starts) / np.add.reduceat(trade_size, starts)
    log_price = np.log(vwap)
    distances = np.diff(bucket)
    nearby = distances <= 3
    if nearby.sum() < 8:
        return math.nan
    short_weights = np.exp(-math.log(2) * (anchor - bucket_ts[1:][nearby]) / 75_000)
    short_returns = np.diff(log_price)[nearby]
    short_variance = np.average(short_returns**2 / distances[nearby], weights=short_weights)
    short_scale = max(0.00006, math.sqrt(short_variance))

    four_back = bucket[1:] - 4
    previous = np.searchsorted(bucket, four_back)
    matches = bucket[previous] == four_back
    if matches.sum() < 8:
        return short_scale
    long_weights = np.exp(-math.log(2) * (anchor - bucket_ts[1:][matches]) / 90_000)
    long_returns = log_price[1:][matches] - log_price[previous[matches]]
    long_variance = np.average(long_returns**2 / 4, weights=long_weights)
    return max(0.00006, math.sqrt(0.4 * short_scale**2 + 0.6 * long_variance))


def generic_multiplier(minutes: int) -> float:
    roots = np.sqrt([0, 60, 300, 900])
    scaled = roots * [0, 1.4056775, 1.2873274, 1.2962815]
    return float(np.interp(math.sqrt(minutes * 60), roots, scaled) / math.sqrt(5))


def observe(ts: np.ndarray, price: np.ndarray, size: np.ndarray, midnight: int) -> dict[int, Observations]:
    reset = np.r_[0, np.where(np.diff(ts) > 45_000, np.arange(1, len(ts)), 0)]
    segment_start = np.maximum.accumulate(reset)
    log_price = np.log(price)
    sigmas = {}
    result = {}
    for horizon in HORIZONS:
        step = horizon * MINUTE_MS
        first = midnight + ((30 * MINUTE_MS + step - 1) // step) * step
        last = midnight + DAY_MS - step
        clocks = np.arange(first, last + 1, step)
        anchor = np.searchsorted(ts, clocks, side="right") - 1
        target_clock = ts[anchor] + step
        target = np.searchsorted(ts, target_clock, side="right") - 1
        valid = ((anchor >= 0) & (clocks - ts[anchor] <= 10_000) & (target_clock <= ts[-1])
                 & (ts[target] > clocks) & (target_clock - ts[target] <= 10_000)
                 & (segment_start[target] == segment_start[anchor]))
        anchor, target = anchor[valid], target[valid]
        for index in np.unique(anchor):
            if index not in sigmas:
                sigmas[index] = generic_sigma(ts, price, size, index, segment_start)
        generic = np.array([sigmas[index] for index in anchor]) * generic_multiplier(horizon)
        supported = np.isfinite(generic)
        anchor, target, generic = anchor[supported], target[supported], generic[supported]
        lag_clock = ts[anchor, None] - np.arange(31) * MINUTE_MS
        lag = np.searchsorted(ts, lag_clock, side="right") - 1
        eligible = (np.all((lag >= 0) & (lag_clock - ts[lag] <= 10_000), axis=1)
                    & (segment_start[anchor] == segment_start[lag[:, -1]]))
        variance = np.mean(np.diff(log_price[lag], axis=1)**2, axis=1)
        minute_scale = np.where(eligible, np.sqrt(horizon * np.maximum(variance, MIN_PER_MINUTE_VARIANCE)), np.nan)
        result[horizon] = Observations(generic, minute_scale, log_price[target] - log_price[anchor])
    return result


def read_archive(entry: tuple[str, str, Path]) -> tuple:
    symbol, day, path = entry
    ts, price, size = read_executions(path, day)
    return symbol, day, observe(ts, price, size, archive_midnight(day)), len(ts)


def merge(cache: dict, symbol: str, horizon: int, days: list[str]) -> tuple[Observations, np.ndarray]:
    records = [cache[symbol, day][horizon] for day in days]
    return (Observations(*(np.concatenate([getattr(record, key) for record in records])
                           for key in ("generic", "minute_scale", "actual"))),
            np.concatenate([np.full(len(record.actual), day) for day, record in zip(days, records)]))


def quantile(scores: np.ndarray) -> float:
    if not len(scores):
        raise ValueError("A calibration cohort has no eligible observations")
    rank = min(len(scores), math.ceil((len(scores) + 1) * COVERAGE))
    return float(np.partition(scores, rank - 1)[rank - 1])


def calibrate(data: Observations) -> dict:
    long = np.isfinite(data.minute_scale)
    return {"generic_all": quantile(np.abs(data.actual) / data.generic),
            "generic": quantile(np.abs(data.actual[long]) / data.generic[long]),
            "minute": quantile(np.abs(data.actual[long]) / data.minute_scale[long]),
            "generic_count": len(data.actual), "long_count": int(long.sum())}


def compare(generic: np.ndarray, width: np.ndarray, actual: np.ndarray, days: np.ndarray) -> dict:
    old_covered, old_width, old_loss = interval_losses(generic, actual)
    covered, new_width, loss = interval_losses(width, actual)
    gain = old_loss - loss
    old_coverage, coverage = float(old_covered.mean()), float(covered.mean())
    return {"origins": len(actual), "valid_days": len(np.unique(days)),
            "generic_coverage": old_coverage, "coverage": coverage,
            "coverage_error_gain": abs(old_coverage - COVERAGE) - abs(coverage - COVERAGE),
            "generic_width_bp": float(old_width.mean()), "width_bp": float(new_width.mean()),
            "generic_score_bp": float(old_loss.mean()), "score_bp": float(loss.mean()),
            "score_gain_bp": float(gain.mean()), "score_gain_95_ci_bp": score_gain_interval(gain, days)}


def score_rows(data: Observations, days: np.ndarray, factors: dict) -> tuple:
    long = np.isfinite(data.minute_scale)
    generic = data.generic[long]
    blend = 0.5 * (factors["generic"] * generic + factors["minute"] * data.minute_scale[long])
    return generic, blend, data.actual[long], days[long]


def pool(groups: list[tuple]) -> dict:
    return compare(*(np.concatenate(parts) for parts in zip(*groups)))


def release_checks(exploratory: list[dict], exploratory_pool: dict,
                   reserved: list[dict], reserved_pool: dict) -> dict:
    return {
        "all_exploratory_blocks_positive": all(block["score_gain_bp"] > 0 for block in exploratory),
        "exploratory_lower_bound_positive": exploratory_pool["score_gain_95_ci_bp"][0] > 0,
        "both_reserved_blocks_positive": all(block["score_gain_bp"] > 0 for block in reserved),
        "reserved_lower_bound_positive": reserved_pool["score_gain_95_ci_bp"][0] > 0,
        "reserved_coverage_improves": reserved_pool["coverage_error_gain"] > 0,
        "reserved_coverage_within_75_to_85_percent": 0.75 <= reserved_pool["coverage"] <= 0.85,
    }


def evaluate(cache: dict, symbol: str, horizon: int) -> dict:
    exploratory, reserved = [], []
    exploratory_rows, reserved_rows, rescaled_rows = [], [], []
    fit_by_period = {}
    for train, test in EXPLORATORY:
        fit, _ = merge(cache, symbol, horizon, archive_days(train))
        factors = calibrate(fit)
        fit_by_period[train] = factors
        data, days = merge(cache, symbol, horizon, archive_days(test))
        blend = score_rows(data, days, factors)
        rescaled = (data.generic, factors["generic_all"] * data.generic, data.actual, days)
        exploratory_rows.append(blend)
        rescaled_rows.append(rescaled)
        exploratory.append({"fit_period": train, "test_period": test, "factors": factors,
                            "blend": compare(*blend), "rescaled_generic": compare(*rescaled)})
    frozen = fit_by_period[OCTOBER]
    for test in RESERVED:
        data, days = merge(cache, symbol, horizon, archive_days(test))
        rows = score_rows(data, days, frozen)
        reserved_rows.append(rows)
        reserved.append({"test_period": test, "blend": compare(*rows)})
    exploratory_pool, reserved_pool = pool(exploratory_rows), pool(reserved_rows)
    checks = release_checks([fold["blend"] for fold in exploratory], exploratory_pool,
                            [fold["blend"] for fold in reserved], reserved_pool)
    return {"exploratory": {"blocks": exploratory, "pooled_blend": exploratory_pool,
                            "pooled_rescaled_generic": pool(rescaled_rows)},
            "reserved": {"fit_period": OCTOBER, "factors": frozen, "blocks": reserved, "pooled": reserved_pool},
            "release_checks": checks, "promote": all(checks.values())}


def sources(roots: list[Path]) -> list[tuple[str, str, Path]]:
    periods = (*RESERVED, *(period for fold in EXPLORATORY for period in fold))
    days = sorted({day for period in periods for day in archive_days(period)})
    entries = []
    for symbol in SYMBOLS:
        for day in days:
            filename = f"{symbol}-trades-{day}.zip"
            paths = [root / filename for root in roots if (root / filename).is_file()]
            if not paths:
                raise ValueError(f"Missing official archive {filename}")
            if len(paths) > 1 and len({hashlib.sha256(path.read_bytes()).digest() for path in paths}) != 1:
                raise ValueError(f"Conflicting copies of {filename}")
            entries.append((symbol, day, paths[0]))
    return entries


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--archive-root", action="append", required=True, type=Path,
                        help="Directory of official daily trade ZIPs. Repeat for separate directories.")
    parser.add_argument("--jobs", type=int, choices=range(1, 9), default=4)
    parser.add_argument("--output", type=Path, help="Write JSON instead of displaying it.")
    args = parser.parse_args()
    entries = sources([root.resolve() for root in args.archive_root])
    cache, archives = {}, []
    with ProcessPoolExecutor(max_workers=args.jobs) as workers:
        for symbol, day, samples, count in workers.map(read_archive, entries):
            cache[symbol, day] = samples
            archives.append({"symbol": symbol, "date": day, "executions": count})
    result = {"nominal_coverage": COVERAGE, "feed": "OKX spot executions without order book quotes",
              "archives": archives, "series": {symbol: {h: evaluate(cache, symbol, h) for h in HORIZONS}
                                               for symbol in SYMBOLS}}
    output = json.dumps(result, indent=2, allow_nan=False) + "\n"
    if args.output is not None:
        args.output.write_text(output, encoding="utf-8")
    else:
        print(output, end="")


if __name__ == "__main__":
    main()
