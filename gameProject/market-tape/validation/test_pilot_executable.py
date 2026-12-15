import io
import tarfile
import tempfile
import unittest
from pathlib import Path

import numpy as np
import orjson

from normalize_okx_book import reconstruct
from pilot_backtest import HOUR, MINUTE, Book, Quote, day_start
from pilot_executable import FEATURES, SPREAD, Linear, Point, Rule, action, features, fit, paired_net_labels, samples


DAY = "2026-11-23"
ORIGIN = day_start(DAY) + 30 * MINUTE
QUOTE = Quote(ORIGIN, 99.99, 100.01, 2.0, 3.0)


def point(features_at=None, targets=None):
    vector = features_at or features(QUOTE, (QUOTE,) * 4, ((0.0, 0.0), (40.0, 100.0)))
    return Point(ORIGIN, DAY, QUOTE, (QUOTE,) * 4, vector, ((0.0, 0.0), (40.0, 100.0)),
                 targets or {5: (20.0, -45.0), 10: None}, {5: 20.0, 10: None})


class ExecutableTest(unittest.TestCase):
    def test_paired_touch_labels_include_fees_and_roundtrip_spreads_once(self):
        exit_quote = Quote(ORIGIN + 5 * MINUTE, 100.49, 100.51, 5.0, 6.0)
        long, short = paired_net_labels(QUOTE, exit_quote)
        self.assertAlmostEqual(long, (100.49 - 100.01 - (100.49 + 100.01) * 0.0005) * 10_000 / 100.01)
        self.assertAlmostEqual(short, (99.99 - 100.51 - (99.99 + 100.51) * 0.0005) * 10_000 / 99.99)
        self.assertIsNone(paired_net_labels(QUOTE, Quote(ORIGIN, 100.49, 100.51, 0.1, 6.0)))

    def test_net_scores_need_no_second_deduction(self):
        linear = Linear(0.0, (0.0,) * len(FEATURES))
        config = Rule(5, linear, linear, 2.0, 3.0)
        self.assertEqual(action(2.1, -24.0, point(), config), 1)
        self.assertEqual(action(-24.0, 2.1, point(), config), -1)
        self.assertEqual(action(2.1, 1.0, point(), config), 0)
        self.assertEqual(action(1.99, -24.0, point(), config), 0)

    def test_spread_changes_shared_cost_but_never_signed_model(self):
        training = []
        for i in range(150):
            vector = (float(i % 17), 0.0, 0.0, 0.0, 0.0, float(i % 6), 1.0, 0.0, 0.0)
            common = -10.0 - 2.0 * vector[SPREAD]
            signed = vector[0] - 5.0
            training.append(point(vector, {5: (common + signed, common - signed), 10: None}))
        config, size = fit(training, 5)
        self.assertEqual(size, 150)
        self.assertEqual(config.long.weights[SPREAD], config.short.weights[SPREAD])
        self.assertLess(config.long.weights[SPREAD], 0.0)
        self.assertGreater(config.long.weights[0], 0.0)
        self.assertLess(config.short.weights[0], 0.0)

    def test_future_labels_are_within_verified_prefix(self):
        class BookStub:
            def at(self, ts):
                return Quote(ts, 99.99, 100.01, 2.0, 3.0)

        cutoff = day_start(DAY) + 2 * HOUR
        rows = samples({DAY: BookStub()}, {}, [DAY], {DAY: cutoff})
        self.assertTrue(rows)
        self.assertTrue(all(row.ts + 10 * MINUTE + 10_000 < cutoff for row in rows))

    def test_book_prefix_requires_future_proof_but_never_uses_that_row(self):
        first = day_start(DAY)
        cutoff = first + HOUR
        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / f"NVDA-USDT-SWAP-L2orderbook-400lv-{DAY}.tar.gz.part"
            snapshot = {"instId": "NVDA-USDT-SWAP", "ts": first, "action": "snapshot",
                        "bids": [["100", "5", "1"]], "asks": [["100.02", "5", "1"]]}
            last = {**snapshot, "ts": cutoff - 100}
            future = {**snapshot, "ts": cutoff + 100, "bids": [["200", "5", "1"]]}

            def pack(rows):
                payload = b"".join(orjson.dumps(row) + b"\n" for row in rows)
                member = tarfile.TarInfo("fixture.data")
                member.size = len(payload)
                with tarfile.open(archive, "w:gz") as package:
                    package.addfile(member, io.BytesIO(payload))

            pack([snapshot, last])
            with self.assertRaisesRegex(ValueError, "does not reach"):
                reconstruct(archive, 250, Path(tmp), 1)
            pack([snapshot, last, future])
            info = reconstruct(archive, 250, Path(tmp), 1)
            book = Book(Path(info["output"]), DAY)
            self.assertEqual(info["coverage_end_ms"], cutoff)
            self.assertIsNone(book.at(cutoff))
            with np.load(info["output"]) as normalized:
                self.assertEqual(normalized["last_event"], cutoff - 100)
                self.assertEqual(normalized["bbo_ts"][4 * 3600], 0)


if __name__ == "__main__":
    unittest.main()
