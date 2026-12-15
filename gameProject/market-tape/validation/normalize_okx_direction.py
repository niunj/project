#!/usr/bin/env python3
"""Summarize OKX public spot or linear perpetual trades for causal research."""

from __future__ import annotations

import argparse
import concurrent.futures
import csv
import hashlib
import io
import json
import math
import re
import zipfile
from dataclasses import dataclass
from datetime import date, datetime, time, timedelta, timezone
from pathlib import Path

ARCHIVE = re.compile(r"(?P<symbol>[A-Z0-9]+-[A-Z0-9]+(?:-SWAP)?)-trades-(?P<day>\d{4}-\d{2}-\d{2})\.zip")
ARCHIVE_ZONE = timezone(timedelta(hours=8))
CDN_ROOT = "https://static.okx.com/cdn/okex/traderecords/trades/daily"
FIELDS = ["ts", "price", "buy_notional", "sell_notional", "unknown_notional", "count"]


@dataclass(slots=True)
class Bucket:
    ts: int
    trade_id: int
    price_text: str
    buy: float = 0.0
    sell: float = 0.0
    unknown: float = 0.0
    count: int = 0

    def add(self, stamp: int, trade_id: int, price_text: str, side: str, notional: float) -> None:
        if (stamp, trade_id) > (self.ts, self.trade_id):
            self.ts, self.trade_id, self.price_text = stamp, trade_id, price_text
        if side == "buy":
            self.buy += notional
        elif side == "sell":
            self.sell += notional
        else:
            self.unknown += notional
        self.count += 1

    def record(self) -> tuple[int, str, str, str, str, int]:
        return (
            self.ts,
            self.price_text,
            format(self.buy, ".14g"),
            format(self.sell, ".14g"),
            format(self.unknown, ".14g"),
            self.count,
        )


def convert(archive: Path, output: Path, step_ms: int, contract_value: float | None = None) -> dict:
    match = ARCHIVE.fullmatch(archive.name)
    if not match:
        raise ValueError(f"Expected an OKX trade archive filename: {archive}")
    symbol, day = match.group("symbol", "day")
    if symbol.endswith("-SWAP") and contract_value is None:
        raise ValueError(f"{archive}: set --contract-value to the exchange's base units per contract")
    size_multiplier = contract_value if symbol.endswith("-SWAP") else 1.0
    session = datetime.combine(date.fromisoformat(day), time(), ARCHIVE_ZONE)
    session_start = int(session.timestamp()) * 1000
    session_end = session_start + 86_400_000
    buckets: dict[int, Bucket] = {}
    raw_count = 0
    first_ts = session_end
    last_ts = session_start

    with zipfile.ZipFile(archive) as package:
        members = [name for name in package.namelist() if name.lower().endswith(".csv")]
        if len(members) != 1:
            raise ValueError(f"{archive}: expected exactly one CSV member")
        with package.open(members[0]) as member:
            rows = csv.reader(io.TextIOWrapper(member, encoding="utf-8-sig", newline=""))
            header = [key.split("/", 1)[0].strip().lower() for key in next(rows)]
            columns = {name: index for index, name in enumerate(header)}
            needed = {"trade_id", "side", "price", "size", "created_time"}
            if not needed <= columns.keys():
                raise ValueError(f"{archive}: missing columns {sorted(needed - columns.keys())}")
            stamp_idx = columns["created_time"]
            id_idx = columns["trade_id"]
            side_idx = columns["side"]
            price_idx = columns["price"]
            size_idx = columns["size"]
            symbol_idx = columns.get("instrument_name")
            for row in rows:
                if len(row) != len(header):
                    raise ValueError(f"{archive}:{rows.line_num}: incorrect column count")
                if symbol_idx is not None and row[symbol_idx] != symbol:
                    raise ValueError(f"{archive}:{rows.line_num}: unexpected instrument")
                stamp = int(row[stamp_idx])
                trade_id = int(row[id_idx])
                price_text = row[price_idx]
                price, size = float(price_text), float(row[size_idx])
                notional = price * size * size_multiplier
                if not (session_start <= stamp < session_end and price > 0 and size > 0 and math.isfinite(notional)):
                    raise ValueError(f"{archive}:{rows.line_num}: invalid trade timestamp, price or size")
                key = stamp // step_ms
                if key not in buckets:
                    buckets[key] = Bucket(stamp, trade_id, price_text)
                buckets[key].add(stamp, trade_id, price_text, row[side_idx].strip().lower(), notional)
                first_ts = min(first_ts, stamp)
                last_ts = max(last_ts, stamp)
                raw_count += 1

    if not buckets:
        raise ValueError(f"{archive}: no executions")
    destination = output / f"{symbol}_{day}.csv"
    temporary = destination.with_suffix(".csv.part")
    with temporary.open("w", encoding="utf-8", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(FIELDS)
        writer.writerows(buckets[key].record() for key in sorted(buckets))
    temporary.replace(destination)
    digest = hashlib.sha256()
    with archive.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return {
        "symbol": symbol,
        "archive_day_utc_plus_8": day,
        "source_url": f"{CDN_ROOT}/{day.replace('-', '')}/{archive.name}",
        "source_sha256": digest.hexdigest(),
        "first_ts": first_ts,
        "last_ts": last_ts,
        "archive_execution_rows": raw_count,
        "output_bins": len(buckets),
        "output_file": destination.name,
    }


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archives", metavar="ARCHIVE", type=Path, nargs="+")
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--seconds", type=int, choices=range(1, 6), default=5)
    parser.add_argument("--jobs", type=int, choices=range(1, 9), default=4)
    parser.add_argument("--contract-value", type=float, help="base units per contract for linear perpetuals")
    args = parser.parse_args()
    if args.contract_value is not None and (not math.isfinite(args.contract_value) or args.contract_value <= 0):
        parser.error("--contract-value must be a finite positive number")
    if len(set(path.name for path in args.archives)) != len(args.archives):
        parser.error("archive names must be unique")
    args.out.mkdir(parents=True, exist_ok=True)
    with concurrent.futures.ProcessPoolExecutor(max_workers=args.jobs) as pool:
        futures = [pool.submit(convert, path, args.out, args.seconds * 1000, args.contract_value) for path in args.archives]
        archives = []
        for future in futures:
            result = future.result()
            archives.append(result)
            print(
                f"{result['output_file']}: {result['archive_execution_rows']:,} executions, "
                f"{result['output_bins']:,} bins",
                flush=True,
            )
    manifest = {"bin_seconds": args.seconds, "archives": archives}
    (args.out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
