import unittest

import numpy as np

from chip_momentum import CHIP_FEATURES, LOG_BIN_WIDTH, chip_features


def price(level: int) -> float:
    return float(np.exp((level + 0.5) * LOG_BIN_WIDTH))


class ChipMomentumTest(unittest.TestCase):
    def test_side_concentration_and_decay_can_be_checked_by_hand(self):
        ts = np.array([60_000, 120_000, 120_000])
        ticks = np.array([[price(1_998), 100, 0, 0], [price(2_002), 0, 100, 0], [price(2_000), 0, 0, 0]])
        row = dict(zip(CHIP_FEATURES, chip_features(ts, ticks, [120_000])[0]))
        self.assertAlmostEqual(row["chip_1m_center_bp"], 4.0 / 3.0)
        self.assertAlmostEqual(row["chip_1m_mean_abs_displacement_bp"], 4.0)
        self.assertAlmostEqual(row["chip_1m_above_minus_below_volume_share"], 1.0 / 3.0)
        self.assertAlmostEqual(row["chip_1m_near_volume_share"], 1.0)
        self.assertAlmostEqual(row["chip_1m_near_signed_flow_share"], -1.0 / 3.0)
        self.assertAlmostEqual(row["chip_1m_near_above_signed_flow_share"], -2.0 / 3.0)
        self.assertAlmostEqual(row["chip_1m_near_below_signed_flow_share"], 1.0 / 3.0)
        self.assertAlmostEqual(row["chip_1m_near_peak_above_minus_below_share"], 1.0 / 3.0)
        self.assertAlmostEqual(row["chip_1m_known_side_share"], 1.0)
        self.assertGreater(row["chip_center_1m_minus_5m_bp"], 0.0)

    def test_future_prints_and_price_outliers_cannot_change_prior_rows(self):
        ts = np.array([5, 60_000, 75_000, 90_000, 135_000, 135_005])
        ticks = np.array([[price(1_998), 2, 0, 0], [price(2_000), 1, 1, 0], [price(2_005), 1, 3, 1],
                          [price(2_003), 1, 0, 1], [price(2_001), 7, 0, 0], [price(2_004), 3, 5, 0]])
        clocks = [30_000, 60_000, 90_000, 135_000]
        baseline = chip_features(ts, ticks, clocks)
        changed_ts = np.r_[ts, 200_000]
        changed_ticks = np.vstack((ticks, [price(-2_000), 125, 0, 0]))
        changed_ticks[4:, 0] = [price(12_000), price(16_000), price(-3_000)]
        changed_ticks[4:, 1:] *= 1_000.0
        changed = chip_features(changed_ts, changed_ticks, clocks)
        np.testing.assert_array_equal(baseline[:3], changed[:3])
        self.assertFalse(np.allclose(baseline[3], changed[3]))

    def test_incremental_histogram_matches_recomputing_each_causal_prefix(self):
        ts = np.array([20_000, 22_000, 22_005, 51_000, 70_000, 105_015, 160_025])
        ticks = np.array([[price(2_000 + rise), 5, 2, 3] for rise in [0, 1, 3, 7, 4, 3, -3]])
        clocks = [15_000, 22_000, 49_000, 71_000, 71_000, 150_000, 180_000]
        vectorized = chip_features(ts, ticks, clocks)
        independent = np.vstack([chip_features(ts, ticks, [clock]) for clock in clocks])
        np.testing.assert_allclose(vectorized, independent, atol=1e-12)
        np.testing.assert_array_equal(vectorized[0], np.zeros(len(CHIP_FEATURES)))
        np.testing.assert_array_equal(vectorized[3], vectorized[4])

    def test_unknown_flow_has_volume_and_no_directional_sign(self):
        ts = np.array([1, 9])
        ticks = np.array([[price(2_000), 0, 0, 2], [price(2_001), 0, 0, 3]])
        row = dict(zip(CHIP_FEATURES, chip_features(ts, ticks, [10])[0]))
        self.assertAlmostEqual(row["chip_1m_near_volume_share"], 1.0)
        self.assertAlmostEqual(row["chip_1m_near_signed_flow_share"], 0.0)
        self.assertAlmostEqual(row["chip_1m_known_side_share"], 0.0)
        self.assertLess(row["chip_1m_center_bp"], 0.0)


if __name__ == "__main__":
    unittest.main()
