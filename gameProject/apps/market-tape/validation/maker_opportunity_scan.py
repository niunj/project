#!/usr/bin/env python3
"""Upper-bound scan for historical maker opportunities from OHLC candles."""
from __future__ import annotations

import argparse
import json
import statistics
from pathlib import Path


def scan(path: Path, maker_fee=0.0002, slip=0.0002, safety_bp=3.0, notional=1000.0) -> dict:
    raw = json.loads(path.read_text())
    ranges = []
    for row in raw["swap"]:
        high, low = float(row[2]), float(row[3])
        mid = (high + low) * 0.5
        ranges.append((high - low) / mid * 10_000)
    hurdle_bp = 2 * maker_fee * 10_000 + 2 * slip * 10_000 + safety_bp
    return {"asset": raw["asset"], "bars": len(ranges), "hurdle_bp": hurdle_bp,
            "median_range_bp": statistics.median(ranges),
            "mean_range_bp": statistics.mean(ranges),
            "p90_range_bp": sorted(ranges)[int(0.90 * len(ranges))],
            "p99_range_bp": sorted(ranges)[int(0.99 * len(ranges))],
            "bars_above_hurdle": sum(value >= hurdle_bp for value in ranges),
            "share_above_hurdle": sum(value >= hurdle_bp for value in ranges) / len(ranges),
            "upper_bound_gross_usdt": notional * sum(max(0.0, value - hurdle_bp) for value in ranges) / 10_000,
            "warning": "OHLC range is not an executable fill or profit; no queue, bid/ask or adverse selection data"}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--maker-fee", type=float, default=0.0002)
    parser.add_argument("--slip", type=float, default=0.0002)
    parser.add_argument("--safety-bp", type=float, default=3.0)
    args = parser.parse_args()
    results = [scan(path, args.maker_fee, args.slip, args.safety_bp)
               for path in sorted(args.out.glob("*-raw.json"))]
    (args.out / "maker-opportunity-scan.json").write_text(json.dumps(results, indent=2))
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
