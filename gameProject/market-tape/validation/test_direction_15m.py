import unittest

import numpy as np

from direction_15m import HORIZON, MINUTE, fit_direction, observations, predict_direction, score


class DirectionResearchTest(unittest.TestCase):
    def test_later_executions_change_target_only(self):
        start = 1790000100000
        time = np.arange(start, start + 2 * 60 * MINUTE, 5000)
        price = 100.0 + np.sin(np.arange(time.size) / 17.0)
        ticks = np.column_stack((price, np.ones_like(price), np.ones_like(price), np.zeros_like(price)))
        original = observations(time, ticks, 15)
        self.assertGreater(original.actual.size, 0)
        cutoff = original.origins[0]
        new_ticks = ticks.copy()
        new_ticks[time > cutoff] *= 1.1
        updated = observations(time, new_ticks, 15)
        np.testing.assert_array_equal(updated.features[0], original.features[0])
        self.assertEqual(updated.scale[0], original.scale[0])
        self.assertNotEqual(updated.actual[0], original.actual[0])
        gaps = (time <= cutoff) | (time > cutoff + HORIZON // 3)
        segmented = observations(time[gaps], ticks[gaps], 15)
        self.assertNotIn(cutoff, segmented.origins)

    def test_direction_is_evaluated_on_both_signs(self):
        features = np.r_[np.full(16, -1.0), np.full(16, 1.0)][:, None]
        target = features[:, 0] * 0.005
        scale = np.full(len(target), 0.01)
        model = fit_direction(features, target / scale, 1, 0.025)
        metrics = score(target, predict_direction(features, scale, model))
        self.assertEqual(metrics["balanced_accuracy"], 1.0)
        self.assertGreater(metrics["improvement_bp"], 0)
        baseline = score(target, np.zeros_like(target))
        self.assertEqual(baseline["improvement_bp"], 0.0)


if __name__ == "__main__":
    unittest.main()
