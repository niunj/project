"""Causal horizon alignment and archive order tests."""
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

import numpy as np

from multi_horizon import (
    MINUTE, endpoint_probability_report, observations, read_okx_trades, reference_interval, relative_observations,
)

START = 1_795_000_020_000


class MultiHorizonTest(unittest.TestCase):
    def setUp(self):
        self.ts = START + np.arange(0, 70 * MINUTE, 5_000) - 2_000
        prices = 100.0 * np.exp(np.floor((self.ts - START) / MINUTE) * 0.001)
        self.ticks = np.column_stack((prices, np.ones(len(prices)), np.ones(len(prices)), np.zeros(len(prices))))

    def test_later_executions_change_labels_only(self):
        baseline = observations(self.ts, self.ticks, 10, 10)
        self.assertGreater(len(baseline.actual), 0)
        cutoff = baseline.clock[0]
        later = self.ticks.copy()
        later[self.ts > cutoff, 0] *= 1.1
        changed = observations(self.ts, later, 10, 10)
        np.testing.assert_array_equal(changed.features[0], baseline.features[0])
        self.assertNotEqual(changed.actual[0], baseline.actual[0])

    def test_relative_short_interval_chronology_and_gap_rejection(self):
        for h in (5, 10, 15):
            batch = relative_observations(self.ts, self.ticks, h, 5)
            self.assertGreater(len(batch.actual), 0)
            np.testing.assert_allclose(batch.scale, 0.001 * np.sqrt(h), atol=1e-11)
        reference = reference_interval(self.ts, self.ticks, 10, 5, 1.5)
        self.assertEqual(reference["target_ms"], self.ts[-1] + 10 * MINUTE)
        self.assertAlmostEqual(reference["low"], self.ticks[-1, 0] * np.exp(-1.5 * 0.001 * np.sqrt(10)))
        keep = (self.ts <= self.ts[-1] - 100_000) | (self.ts >= self.ts[-1] - 10_000)
        self.assertEqual(reference_interval(self.ts[keep], self.ticks[keep], 10, 5, 1.5), {})

    def test_raw_archive_orders_exchange_ids_with_same_millisecond(self):
        with TemporaryDirectory() as temp:
            archive = Path(temp) / "ANT-USDT-SWAP-trades-2026-12-06.zip"
            with ZipFile(archive, "w") as zipped:
                zipped.writestr("trades.csv", "instrument_name,trade_id,price,created_time\n"
                               "ANT-USDT-SWAP,42,102.0,1796600000000\n"
                               "ANT-USDT-SWAP,40,100.0,1796599999999\n"
                               "ANT-USDT-SWAP,41,101.0,1796600000000\n")
            ts, prices = read_okx_trades(archive)
            self.assertEqual(ts.tolist(), [1796599999999, 1796600000000, 1796600000000])
            self.assertEqual(prices[:, 0].tolist(), [100.0, 101.0, 102.0])

    def test_endpoint_probabilities_use_only_development_and_keep_flat(self):
        development = np.array([0.1, 0.02, 0.2, -0.01])
        holdout = np.array([0.1, -0.2, 0.0])
        result = endpoint_probability_report(development, holdout)
        self.assertEqual(result["development_counts"], {"up": 3, "down": 1, "flat": 0})
        self.assertEqual(result["holdout_counts"], {"up": 1, "down": 1, "flat": 1})
        probabilities = result["historical_probabilities"]
        self.assertAlmostEqual(sum(probabilities.values()), 1.0)
        self.assertAlmostEqual(probabilities["flat"], 0.5 / 5.5)
        self.assertAlmostEqual(probabilities["up"], 3.5 / 5.5)
        self.assertEqual(probabilities, endpoint_probability_report(development, -holdout)["historical_probabilities"])
        self.assertLess(result["holdout_scores"]["equal_direction"]["brier"],
                        result["holdout_scores"]["historical"]["brier"])
        self.assertIsNone(endpoint_probability_report(development, np.array([0.0]))
                          ["holdout_scores"]["historical"]["moving_brier"])


if __name__ == "__main__":
    unittest.main()
