from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

import numpy as np

from okx_interval_blend import (
    Observations, archive_midnight, calibrate, observe, read_executions, release_checks, score_rows,
)


class OkxIntervalBlendTest(unittest.TestCase):
    def test_archive_order_uses_trade_id_within_same_millisecond(self):
        day = "2026-11-01"
        anchor = archive_midnight(day)
        with TemporaryDirectory() as directory:
            path = Path(directory) / "BTC-USDT-trades-2026-11-01.zip"
            with ZipFile(path, "w") as archive:
                archive.writestr("trades.csv", "trade_id,created_time,size,price\n"
                                 f"12,{anchor + 1000},1,103\n"
                                 f"10,{anchor},3,100\n"
                                 f"11,{anchor + 1000},2,101\n")
            ts, price, size = read_executions(path, day)
        np.testing.assert_array_equal(ts, [anchor, anchor + 1000, anchor + 1000])
        np.testing.assert_array_equal(price, [100, 101, 103])
        np.testing.assert_array_equal(size, [3, 2, 1])

    def test_future_prices_change_target_but_not_first_forecast_width(self):
        origin = archive_midnight("2026-11-01")
        seconds = np.arange(50 * 60 + 1)
        trades = origin + 1000 * seconds
        price = 100 * np.exp(0.00001 * seconds + 0.001 * np.sin(seconds / 40))
        changed = np.where(seconds > 30 * 60, price * 1.025, price)
        base = observe(trades, price, np.ones_like(price), origin)[15]
        shock = observe(trades, changed, np.ones_like(price), origin)[15]
        self.assertGreater(len(base.actual), 0)
        self.assertTrue(np.isfinite(base.minute_scale[0]))
        self.assertEqual(base.generic[0], shock.generic[0])
        self.assertEqual(base.minute_scale[0], shock.minute_scale[0])
        self.assertAlmostEqual(shock.actual[0] - base.actual[0], np.log(1.025))

        gap = (seconds < 10 * 60) | (seconds > 10 * 60 + 45)
        with_gap = observe(trades[gap], price[gap], np.ones_like(price[gap]), origin)[15]
        self.assertTrue(np.isfinite(with_gap.generic[0]))
        self.assertTrue(np.isnan(with_gap.minute_scale[0]))

    def test_blend_calibrates_each_width_on_shared_long_cohort(self):
        data = Observations(generic=np.array([2., 4., 10.]),
                            minute_scale=np.array([1., 2., np.nan]),
                            actual=np.array([4., -4., 200.]))
        factors = calibrate(data)
        self.assertEqual(factors, {
            "generic_all": 20., "generic": 2., "minute": 4., "generic_count": 3, "long_count": 2,
        })
        generic, blend, actual, days = score_rows(data, np.array(["a", "b", "c"]), factors)
        np.testing.assert_array_equal(generic, [2, 4])
        np.testing.assert_array_equal(blend, [4, 8])
        np.testing.assert_array_equal(actual, [4, -4])
        np.testing.assert_array_equal(days, ["a", "b"])

    def test_reserved_confidence_gate_blocks_inconclusive_gains(self):
        positive = {"score_gain_bp": 1.0}
        credible = {"score_gain_95_ci_bp": [0.2, 1.9], "coverage": 0.79, "coverage_error_gain": 0.03}
        self.assertTrue(all(release_checks([positive] * 3, credible, [positive] * 2, credible).values()))
        weak = {**credible, "score_gain_95_ci_bp": [-0.1, 1.9]}
        checks = release_checks([positive] * 3, credible, [positive] * 2, weak)
        self.assertFalse(checks["reserved_lower_bound_positive"])
        self.assertTrue(checks["both_reserved_blocks_positive"])


if __name__ == "__main__":
    unittest.main()
