"""Rebuild causal BBO states on a fixed clock from OKX 400-level archives."""

from __future__ import annotations

import argparse
from concurrent.futures import ProcessPoolExecutor
from datetime import date
import heapq
import math
from pathlib import Path
import re
import tarfile

import numpy as np
import orjson


FILENAME = re.compile(r"(?P<symbol>[A-Z0-9]+(?:-[A-Z0-9]+)+)-L2orderbook-400lv-(?P<day>\d{4}-\d{2}-\d{2})\.tar\.gz")
SECONDS_PER_DAY = 86_400
MAX_GAP_MS = 5_000


class Side:
    def __init__(self, sign: int) -> None:
        self.sign = sign
        self.amounts: dict[float, float] = {}
        self.levels: list[float] = []

    def replace(self, rows: list) -> None:
        self.amounts = {float(price) * self.sign: float(size) for price, size, _ in rows if float(size) > 0.0}
        self.levels = list(self.amounts)
        heapq.heapify(self.levels)

    def apply(self, rows: list) -> None:
        for price, size, _ in rows:
            key = float(price) * self.sign
            quantity = float(size)
            if quantity > 0:
                if key not in self.amounts:
                    heapq.heappush(self.levels, key)
                self.amounts[key] = quantity
            else:
                self.amounts.pop(key, None)
        if len(self.levels) > 2 * len(self.amounts) + 256:
            self.levels = list(self.amounts)
            heapq.heapify(self.levels)

    def best(self) -> tuple[float, float]:
        while self.levels and self.levels[0] not in self.amounts:
            heapq.heappop(self.levels)
        if not self.levels:
            return math.nan, math.nan
        first = self.levels[0]
        return first * self.sign, self.amounts[first]


def imbalance(before: tuple, after: tuple) -> float:
    old_bid, old_ask, old_bid_size, old_ask_size = before
    bid, ask, bid_size, ask_size = after
    return ((bid_size if bid >= old_bid else 0.0) - (old_bid_size if bid <= old_bid else 0.0)
            - (ask_size if ask <= old_ask else 0.0) + (old_ask_size if ask >= old_ask else 0.0))


def reconstruct(path: Path, grid_ms: int = 1_000, output_dir: Path | None = None,
                cutoff_hour: int | None = None) -> dict:
    archive_name = path.name.removesuffix(".part") if cutoff_hour is not None else path.name
    name = FILENAME.fullmatch(archive_name)
    if not name:
        raise ValueError(f"Invalid OKX 400-level filename: {path}")
    day = date.fromisoformat(name["day"])
    first_clock = int(np.datetime64(day, "ms").astype("int64"))
    end = first_clock + SECONDS_PER_DAY * 1_000
    coverage_end = first_clock + cutoff_hour * 3_600_000 if cutoff_hour is not None else end
    if grid_ms not in (100, 250, 1_000):
        raise ValueError("Expected a 100, 250, or 1000 ms grid")
    times = np.arange(first_clock, end, grid_ms)
    sample_time = np.zeros_like(times)
    book_time = np.zeros_like(times)
    prices = np.full((4, times.size), np.nan)
    ofi = np.zeros(times.size)
    segments = np.zeros_like(times)
    bid, ask = Side(-1), Side(1)
    index = last_event = first_event = bbo_event = messages = snapshots = invalid = continuity = largest_gap = 0
    state = None
    pressure = 0.0
    verified_cutoff = cutoff_hour is None

    def sample() -> None:
        nonlocal index, pressure
        if state is not None:
            sample_time[index] = last_event
            book_time[index] = bbo_event
            prices[:, index] = state
        ofi[index] = pressure
        segments[index] = continuity
        pressure = 0.0
        index += 1

    with tarfile.open(path, "r|gz") as package:
        found = False
        for member in package:
            if not member.isfile():
                continue
            if found or not member.name.endswith(".data"):
                raise ValueError(f"{path}: expected one .data member")
            found = True
            with package.extractfile(member) as stream:
                for line in stream:
                    if not line.strip():
                        continue
                    row = orjson.loads(line)
                    stamp = int(row["ts"])
                    if row["instId"] != name["symbol"] or not first_clock <= stamp < end or stamp < last_event:
                        raise ValueError(f"{path}: misordered or wrong-instrument data")
                    if cutoff_hour is not None and stamp >= coverage_end:
                        # The first actual event at/after the boundary verifies completed coverage.
                        while index < times.size and times[index] < coverage_end:
                            sample()
                        state, pressure = None, 0.0
                        verified_cutoff = True
                        break
                    if not first_event:
                        first_event = stamp
                    while index < times.size and times[index] < stamp:
                        sample()
                    gap = stamp - last_event if last_event else 0
                    largest_gap = max(largest_gap, gap)
                    messages += 1
                    if row["action"] == "snapshot":
                        snapshots += 1
                        continuity += 1
                        bid.replace(row["bids"])
                        ask.replace(row["asks"])
                        state, pressure = None, 0.0
                    elif row["action"] == "update" and snapshots:
                        bid.apply(row["bids"])
                        ask.apply(row["asks"])
                        if gap > MAX_GAP_MS:
                            continuity += 1
                            state, pressure = None, 0.0
                    else:
                        raise ValueError(f"{path}: update without a valid snapshot")
                    bid_price, bid_size = bid.best()
                    ask_price, ask_size = ask.best()
                    if not 0 < bid_price < ask_price:
                        if state is not None:
                            continuity += 1
                        invalid += 1
                        state, pressure = None, 0.0
                    else:
                        current = (bid_price, ask_price, bid_size, ask_size)
                        if state is not None:
                            pressure += imbalance(state, current)
                        if current != state:
                            bbo_event = stamp
                        state = current
                    last_event = stamp
            if cutoff_hour is not None and verified_cutoff:
                break
    if not snapshots:
        raise ValueError(f"{path}: no initial snapshot")
    if not verified_cutoff:
        raise ValueError(f"{path}: downloaded prefix does not reach {cutoff_hour:02d}:00 UTC")
    while index < times.size:
        sample()
    directory = output_dir if output_dir is not None else path.parent
    suffix = "" if grid_ms == 1_000 else f"-{grid_ms}ms"
    destination = directory / (archive_name.removesuffix(".tar.gz") + suffix + ".npz")
    pending = destination.with_suffix(".npz.part")
    with pending.open("wb") as stream:
        np.savez_compressed(stream, ts=times, quote_ts=sample_time, bbo_ts=book_time, bid=prices[0], ask=prices[1],
                            bid_size=prices[2], ask_size=prices[3], ofi=ofi, segment=segments, messages=messages,
                            snapshots=snapshots, crosses=invalid, largest_gap=largest_gap,
                            first_event=first_event, last_event=last_event, coverage_end_ms=coverage_end)
    pending.replace(destination)
    return {"output": str(destination), "messages": messages, "snapshots": snapshots,
            "invalid_books": invalid, "coverage_end_ms": coverage_end}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, nargs="+")
    parser.add_argument("--jobs", type=int, choices=range(1, 9), default=2)
    parser.add_argument("--grid-ms", type=int, choices=(100, 250, 1_000), default=1_000)
    parser.add_argument("--output-dir", type=Path)
    parser.add_argument("--cutoff-hour-utc", type=int, choices=range(1, 24),
                        help="Require a verified prefix through this UTC hour; later grid states are unavailable")
    args = parser.parse_args()
    if args.output_dir is not None:
        args.output_dir.mkdir(parents=True, exist_ok=True)
    with ProcessPoolExecutor(max_workers=args.jobs) as workers:
        for result in workers.map(reconstruct, args.archive, [args.grid_ms] * len(args.archive),
                                  [args.output_dir] * len(args.archive), [args.cutoff_hour_utc] * len(args.archive)):
            print(result, flush=True)


if __name__ == "__main__":
    main()
