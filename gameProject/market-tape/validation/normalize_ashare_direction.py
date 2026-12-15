#!/usr/bin/env python3
"""Convert the Mirro-Ex A-share transaction parquet to causal 5-second bins."""

from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path

import polars as pl

SOURCE = "https://huggingface.co/datasets/cooronxon/AShareTickData/blob/main/TickData/Transaction.parquet"
LOCAL_OFFSET_MS = 8 * 3_600_000
BIN_MS = 5_000
DAY_MS = 86_400_000
RESEARCH_COLUMNS = ["ts", "price", "buy_notional", "sell_notional", "unknown_notional", "count"]


def local_clock_ms(hours: int, minutes: int) -> int:
    return (hours * 60 + minutes) * 60_000


def summarize(source: Path) -> pl.DataFrame:
    data = pl.scan_parquet(source).select(
        "code", "message_number", "channel", "deal_type", "price", "volume",
        pl.col("time").dt.epoch(time_unit="ms").alias("ts"),
    )
    clock = (pl.col("ts") + LOCAL_OFFSET_MS) % DAY_MS
    sse = pl.col("code").str.ends_with(".XSHG")
    szse = pl.col("code").str.ends_with(".XSHE")
    active_side = pl.col("deal_type")
    morning = clock.is_between(local_clock_ms(9, 30), local_clock_ms(11, 30))
    afternoon = clock.is_between(local_clock_ms(13, 0), local_clock_ms(14, 57), closed="left")
    data = data.filter(
        (sse & active_side.is_in(["B", "S", "N"]) | szse & (active_side == "F"))
        & (pl.col("price") > 0) & (pl.col("volume") > 0)
        & (morning | afternoon)
    ).with_columns(
        (pl.col("ts") // BIN_MS).alias("bin"),
        (pl.col("price").cast(pl.Float64) * pl.col("volume").cast(pl.Float64)).alias("notional"),
    )
    buy = sse & (active_side == "B")
    sell = sse & (active_side == "S")
    return (
        data.group_by("code", "bin")
        .agg(
            pl.col("ts").max(),
            pl.col("price").sort_by("ts", "message_number", "channel").last(),
            pl.col("notional").filter(buy).sum().alias("buy_notional"),
            pl.col("notional").filter(sell).sum().alias("sell_notional"),
            pl.col("notional").filter(~(buy | sell)).sum().alias("unknown_notional"),
            pl.len().alias("count"),
        )
        .with_columns(
            pl.from_epoch(pl.col("ts") + LOCAL_OFFSET_MS, time_unit="ms")
            .dt.date().cast(pl.String).alias("date")
        )
        .sort("code", "ts")
        .collect()
    )


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    digest = hashlib.sha256()
    with args.source.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    groups = summarize(args.source).partition_by("code", "date", as_dict=True)
    if not groups:
        parser.error("no eligible execution rows in the requested source")
    manifest = {"source": SOURCE, "source_sha256": digest.hexdigest(), "bin_seconds": BIN_MS // 1000, "files": []}
    for (symbol, day), partition in groups.items():
        name = f"{symbol}_{day}.csv"
        output = args.out / name
        temporary = output.with_suffix(".csv.part")
        partition.select(RESEARCH_COLUMNS).write_csv(temporary)
        temporary.replace(output)
        manifest["files"].append({
            "symbol": symbol,
            "exchange_day": day,
            "first_ts": partition["ts"].min(),
            "last_ts": partition["ts"].max(),
            "execution_rows": partition["count"].sum(),
            "output_bins": partition.height,
            "output_file": name,
        })
    (args.out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    print(f"Normalized {sum(row['execution_rows'] for row in manifest['files']):,} executions across {len(groups)} pair-days")


if __name__ == "__main__":
    main()
