import tempfile
import unittest
from pathlib import Path
from zipfile import ZipFile

import numpy as np

from pilot_backtest import (Book, Decision, HORIZON, LATENCY, MINUTE, Quote, day_start, feature_values,
                            flow_at, pnl, read_trade_archive, simulate, summary)


class PilotBacktestTest(unittest.TestCase):
    def test_causal_bbo_and_depth(self):
        book = Book.__new__(Book)
        book.clock = np.array([10_000, 10_250, 10_500, 10_750])
        book.stamps = np.array([8_000, 8_000, 10_490, 10_720])
        book.columns = tuple(np.array(column) for column in (
            [100.0, 100.0, 101.0, 103.0],
            [100.1, 100.1, 101.1, 102.0],
            [2.0, 2.0, 2.0, 2.0],
            [3.0, 3.0, 3.0, 3.0],
        ))
        self.assertEqual(book.at(10_000).bid, 100.0)
        self.assertIsNone(book.at(10_499), "must not take the first quote after the scheduled time")
        self.assertEqual(book.at(10_500).bid, 101.0)
        self.assertIsNone(book.at(10_750), "crossed books cannot execute")

    def test_raw_flow_reads_timezone_and_excludes_left_edge(self):
        origin = day_start("2026-12-01") + 16 * MINUTE
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "NVDA-USDT-SWAP-trades-2026-12-01.zip"
            with ZipFile(archive, "w") as container:
                container.writestr("trades.csv", (
                    "instrument_name,trade_id,side,price,size,created_time,source\n"
                    f" NVDA-USDT-SWAP,1,buy,100,99,{origin - 5 * MINUTE},0\n"
                    f" NVDA-USDT-SWAP,2,buy,100,2,{origin - 5 * MINUTE + 1},0\n"
                    f" NVDA-USDT-SWAP,3,sell,100,1,{origin},0\n"
                    f" NVDA-USDT-SWAP,3,sell,100,1,{origin},0\n"
                    f" NVDA-USDT-SWAP,4,buy,100,99,{origin + 1},0\n"
                ))
            minutes, info = read_trade_archive(archive)
        self.assertEqual(info["duplicate_ids"], 1)
        self.assertAlmostEqual(flow_at(minutes, origin), 1.0 / 3.0)

    def test_buy_and_sell_lift_correct_touch_with_two_fees(self):
        day = "2026-12-01"
        start = day_start(day) + 10 * 60 * MINUTE + 20 * MINUTE
        first = Quote(start, 100.0, 100.1, 2.0, 3.0)
        second = Quote(start + HORIZON, 100.4, 100.5, 6.0, 4.0)

        class KnownBook:
            def at(self, stamp):
                return {start + LATENCY: first, start + HORIZON + LATENCY: second}.get(stamp)

        values = feature_values(first, (first, first, first), 0)
        candidate = Decision(start, day, values, 5.0, first, (first, first, first))
        long = simulate([candidate], [100.0], {day: KnownBook()}, 0, 50, [])[0]
        short = simulate([candidate], [-100.0], {day: KnownBook()}, 0, 50, [])[0]
        self.assertEqual((long["entry_price"], long["exit_price"]), (100.1, 100.4))
        self.assertEqual((short["entry_price"], short["exit_price"]), (100.0, 100.5))
        self.assertAlmostEqual(long["net_usdt"], pnl(100.1, 100.4, 1, 5)[2])
        self.assertEqual(summary([long, short])["profitable"], 1)

    def test_missing_exit_locks_same_day_and_exact_overlap(self):
        day = "2026-12-01"
        start = day_start(day) + 10 * 60 * MINUTE + 20 * MINUTE
        first = Quote(start, 100.0, 100.1, 2.0, 3.0)
        values = feature_values(first, (first, first, first), 0)
        signals = [Decision(start + offset, day, values, 5.0, first, (first, first, first))
                   for offset in (0, HORIZON, HORIZON + MINUTE)]

        class MissingExit:
            def at(self, stamp):
                return None if stamp == start + HORIZON + LATENCY else first

        class FullBook:
            def at(self, stamp):
                return first

        unresolved = simulate(signals, [100.0] * 3, {day: MissingExit()}, 0, 50, [])
        self.assertEqual([row["outcome"] for row in unresolved], ["missing_exit"])
        settled = simulate(signals, [100.0] * 3, {day: FullBook()}, 0, 50, [])
        self.assertEqual([row["decision_ms"] for row in settled], [start, start + HORIZON + MINUTE])

    def test_funding_guard_omits_boundary_crossing(self):
        day = "2026-12-01"
        start = day_start(day) + 10 * 60 * MINUTE + 50 * MINUTE
        quote = Quote(start, 100.0, 100.1, 2, 3)
        values = feature_values(quote, (quote, quote, quote), 0)
        row = Decision(start, day, values, 5.0, quote, (quote, quote, quote))
        self.assertEqual(simulate([row], [100], {}, 0, 50, []), [])


if __name__ == "__main__":
    unittest.main()
