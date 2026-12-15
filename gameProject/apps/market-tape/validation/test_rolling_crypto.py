import tempfile
import unittest
from datetime import date, datetime, time
from pathlib import Path
from zipfile import ZipFile

import numpy as np

from direction_15m import MINUTE
from normalize_okx_direction import ARCHIVE_ZONE
from rolling_crypto import (
    HISTORICAL_WINDOWS, archive_day, evaluate, fit_fold, parse_fold, read_archive, score_forecasts, trailing_counts,
)


def synthetic(day, seed):
    midnight = int(datetime.combine(date.fromisoformat(day), time(), ARCHIVE_ZONE).timestamp() * 1_000)
    stamps = np.arange(midnight, midnight + 1_440 * MINUTE, 5_000, dtype=np.int64)
    rng = np.random.default_rng(seed)
    prices = 100 + np.cumsum(rng.normal(0, 0.01, size=len(stamps)))
    ticks = np.column_stack((prices, rng.random(len(stamps)), rng.random(len(stamps)), np.zeros(len(stamps))))
    return stamps, ticks


def day_observations(ts, ticks, horizon=5):
    volumes = np.vstack((np.zeros(3), np.cumsum(ticks[:, 1:4], axis=0)))
    return archive_day(ts, ticks, volumes, horizon)


class RollingCryptoTest(unittest.TestCase):
    def test_raw_order_uses_execution_timestamp_and_trade_id(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "BTC-USDT-trades-2026-09-21.zip"
            with ZipFile(path, "w") as archive:
                archive.writestr("trades.csv", "instrument_name,trade_id,side,price,size,created_time,source\n"
                                 '"BTC-USDT",4,"buy",103,3,10000,0\n'
                                 '"BTC-USDT",2,"sell",101,2,5000,0\n'
                                 '"BTC-USDT",1,"buy",100,1,5000,0\n')
            stamps, ticks, count = read_archive(path, "BTC-USDT")
            self.assertEqual(count, 3)
            np.testing.assert_array_equal(stamps, [5_000, 5_000, 10_000])
            np.testing.assert_array_equal(ticks, [[100, 100, 0, 0], [101, 0, 202, 0], [103, 309, 0, 0]])
            with self.assertRaisesRegex(ValueError, "wrong symbol"):
                read_archive(path, "ETH-USDT")

    def test_recent_counts_exclude_the_current_and_future_windows(self):
        span = 5 * MINUTE
        clock = 200 * span
        ends = [clock - (HISTORICAL_WINDOWS + 1) * span, clock - HISTORICAL_WINDOWS * span,
                clock - span, clock, clock + span]
        classes = np.array([2, 0, 1, 2, 2])
        np.testing.assert_array_equal(trailing_counts(np.array([clock]), np.array(ends), classes, 5), [[1, 1, 0]])

    def test_future_prices_and_flow_do_not_change_origin_features(self):
        ts, ticks = synthetic("2026-09-21", 12)
        original = day_observations(ts, ticks)
        cutoff = ts[0] + 50 * MINUTE
        changed = ticks.copy()
        changed[ts > cutoff, :3] *= 2
        after = day_observations(ts, changed)
        before_index = np.searchsorted(original.samples.clock, cutoff)
        after_index = np.searchsorted(after.samples.clock, cutoff)
        np.testing.assert_array_equal(original.samples.features[before_index], after.samples.features[after_index])
        self.assertNotEqual(original.samples.actual[before_index], after.samples.actual[after_index])

    def test_test_outcomes_never_change_fitted_coefficients_or_interval_multipliers(self):
        data = {day: day_observations(*synthetic(day, seed)) for day, seed in
                [("2026-09-01", 12), ("2026-09-02", 21), ("2026-09-21", 32)]}
        fold = parse_fold("september:2026-09-01:2026-09-02:2026-09-21:2026-09-21")
        first, original = fit_fold(data, fold, 5)
        data["2026-09-21"].samples.actual *= -10
        second, changed = fit_fold(data, fold, 5)
        self.assertEqual(first["fit_parameters"], second["fit_parameters"])
        self.assertEqual(first["missing_archives"], [])
        self.assertNotEqual(score_forecasts(**original)["direction"]["mae_bp"],
                            score_forecasts(**changed)["direction"]["mae_bp"])
        interval = score_forecasts(**changed)["interval"]
        self.assertEqual(interval["models"]["fixed_on_30m"]["n"], interval["models"]["adaptive_30m"]["n"])
        self.assertEqual(interval["models"]["adaptive_30m"]["n"], first["test_origins_with_30m"])

    def test_cross_fold_date_reuse_is_rejected(self):
        first = parse_fold("september:2026-06-01:2026-06-30:2026-09-21:2026-09-27")
        reused = parse_fold("november:2026-09-25:2026-10-31:2026-11-09:2026-11-15")
        with self.assertRaisesRegex(ValueError, "must be disjoint"):
            evaluate([], ["BTC-USDT"], [first, reused], 0)


if __name__ == "__main__":
    unittest.main()
