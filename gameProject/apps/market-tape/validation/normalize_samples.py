#!/usr/bin/env python3
"""Convert local public tick samples into one trade/quote CSV pair per session."""

import argparse
import csv
import io
from contextlib import contextmanager
from datetime import date, datetime
from itertools import groupby, zip_longest
from pathlib import Path
from zipfile import ZipFile
from zoneinfo import ZoneInfo

NEW_YORK = ZoneInfo("America/New_York")
TRADE_COLUMNS = ("ts", "price", "size", "side", "id", "sub_ms")
QUOTE_COLUMNS = ("ts", "bid", "ask", "bid_size", "ask_size", "sub_ms")


def midnight_ms(session):
    return int(datetime.combine(session, datetime.min.time(), NEW_YORK).timestamp()) * 1000


@contextmanager
def output_session(out, symbol, session):
    prefix = f"{symbol}_{session.isoformat()}"
    with (out / f"{prefix}.csv").open("w", newline="", encoding="utf-8") as trades, (
        out / f"{prefix}_quotes.csv"
    ).open("w", newline="", encoding="utf-8") as quotes:
        trade_writer = csv.writer(trades, lineterminator="\n")
        quote_writer = csv.writer(quotes, lineterminator="\n")
        trade_writer.writerow(TRADE_COLUMNS)
        quote_writer.writerow(QUOTE_COLUMNS)
        yield trade_writer, quote_writer


def normalize_lobster(source, out):
    with ZipFile(source) as archive:
        message_name = next(name for name in archive.namelist() if "_message_" in name)
        book_name = next(name for name in archive.namelist() if "_orderbook_" in name)
        symbol, day, _, _, _, level = Path(message_name).stem.rsplit("_", 5)
        if level != "1":
            raise ValueError("Expected an official LOBSTER level-1 ZIP")
        session = date.fromisoformat(day)
        base = midnight_ms(session)
        with (
            io.TextIOWrapper(archive.open(message_name), encoding="ascii") as messages,
            io.TextIOWrapper(archive.open(book_name), encoding="ascii") as quotes,
            output_session(out, symbol, session) as (trade_writer, quote_writer),
        ):
            prior_quote = None
            prior_stamp = (0, 0)
            num_trades = num_quotes = 0
            rows = zip_longest(csv.reader(messages), csv.reader(quotes))
            for row_id, (message, bbo) in enumerate(rows, start=1):
                if not message or not bbo:
                    raise ValueError(f"Message and book rows diverge at row {row_id}")
                clock, event, _, shares, price, resting_side = message
                seconds, _, fraction = clock.partition(".")
                ms, sub_ms = divmod(int(fraction[:9].ljust(9, "0")), 1_000_000)
                ts = base + int(seconds) * 1000 + ms
                if (ts, sub_ms) < prior_stamp:
                    raise ValueError(f"Event timestamps out of order at row {row_id}")
                prior_stamp = (ts, sub_ms)
                if event in ("4", "5") and int(price) > 0 and int(shares) > 0:
                    trade_writer.writerow((ts, int(price) / 10_000, shares, -int(resting_side), row_id, sub_ms))
                    num_trades += 1
                if bbo != prior_quote:
                    ask, ask_size, bid, bid_size = map(int, bbo)
                    quote_writer.writerow((
                        ts, bid / 10_000 if bid_size > 0 else 0, ask / 10_000 if ask_size > 0 else 0,
                        bid_size, ask_size, sub_ms,
                    ))
                    prior_quote = bbo
                    num_quotes += 1
        print(f"{symbol} {session}: {num_trades:,} trades, {num_quotes:,} quote changes")


def normalize_kibot(source, symbol, out):
    with source.open(encoding="ascii", newline="") as rows:
        prior_session = date.min
        sessions = groupby((row for row in csv.reader(rows) if row), key=lambda row: row[0])
        for day, session_rows in sessions:
            month, day_of_month, year = map(int, day.split("/"))
            session = date(year, month, day_of_month)
            if session <= prior_session:
                raise ValueError(f"Trading dates out of order in {source.name}: {day}")
            prior_session = session
            base = midnight_ms(session)
            with output_session(out, symbol, session) as (trade_writer, quote_writer):
                prior_quote = None
                prior_clock = ""
                num_trades = num_quotes = 0
                for row_id, (_, clock, price, bid, ask, shares) in enumerate(session_rows, start=1):
                    if clock < prior_clock:
                        raise ValueError(f"Trade times out of order at {day}, {clock}")
                    prior_clock = clock
                    if not "09:30:00" <= clock < "16:00:00" or float(price) <= 0 or int(shares) <= 0:
                        continue
                    hour, minute, second = map(int, clock.split(":"))
                    ts = base + (hour * 3600 + minute * 60 + second) * 1000
                    trade_writer.writerow((ts, price, shares, 0, row_id, 0))
                    num_trades += 1
                    if (bid, ask) != prior_quote:
                        # Kibot publishes trade-time NBBO prices at second resolution without sizes.
                        quote_writer.writerow((ts, bid, ask, 0, 0, 0))
                        prior_quote = (bid, ask)
                        num_quotes += 1
            print(f"{symbol} {session}: {num_trades:,} trades, {num_quotes:,} quote changes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    lobster = modes.add_parser("lobster", help="NASDAQ ITCH sample ZIP files from LOBSTER")
    lobster.add_argument("sources", nargs="+", type=Path)
    lobster.add_argument("--out", required=True, type=Path)
    kibot = modes.add_parser("kibot", help="Kibot Tick + bid/ask CSV sample")
    kibot.add_argument("source", type=Path)
    kibot.add_argument("--symbol", required=True)
    kibot.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    if args.mode == "lobster":
        for source in args.sources:
            normalize_lobster(source, args.out)
    else:
        normalize_kibot(args.source, args.symbol.upper(), args.out)


if __name__ == "__main__":
    main()
