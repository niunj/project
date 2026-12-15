import unittest

import numpy as np

from related_direction import GRID_MS, basis_innovation, metrics, observe, outcome


def book() -> dict:
    seconds = np.arange(0, 120_000, GRID_MS)
    rows = len(seconds)
    mid = np.full(rows, 100.0)
    return {"time": seconds, "bid": mid - 0.01, "ask": mid + 0.01, "mid": mid,
            "depth": np.full(rows, 6.0), "imbalance": np.zeros(rows), "spread": np.full(rows, 2.0),
            "flow": np.zeros(rows), "segment": np.zeros(rows, dtype=int),
            "ok": np.ones(rows, dtype=bool), "age": np.zeros(rows)}


class RelatedDirectionTest(unittest.TestCase):
    def test_future_related_price_changes_leave_earlier_features_equal(self):
        main, other = book(), book()
        original = observe(main, other, 1_000)
        split = 340
        other["mid"][split:] += 15.0
        changed = observe(main, other, 1_000)
        earlier_rows = (split * GRID_MS - 60_000) // 1_000
        self.assertTrue(np.any(np.abs(basis_innovation(main, other)[split:]) > 0))
        np.testing.assert_array_equal(original[1][:earlier_rows], changed[1][:earlier_rows])

    def test_delay_can_turn_a_direction_hit_into_a_flat_event(self):
        single = book()
        origin = np.array([300])
        single["mid"][302:] += 0.05
        single["bid"][302:] += 0.05
        single["ask"][302:] += 0.05
        for delay, expected in [(250, 1), (1_000, 0)]:
            labels = outcome(single, origin, 1_000, delay)
            self.assertEqual(labels[0][0], expected)
            self.assertEqual(labels[1][0], expected)

    def test_missing_and_flat_labels_count_as_misses_after_trigger(self):
        result = metrics(np.array([True, True, True]), np.array([1, 1, 1]),
                         (np.array([1, 0, 0]), np.array([0, 0, 0]), np.array([True, True, False])))
        self.assertEqual(result["direction_hit_rate"], 1 / 3)
        self.assertEqual(result["move_only_direction_rate"], 1.0)
        self.assertEqual(result["spread_clear_rate"], 0.0)
        self.assertEqual(result["unknown_endpoints"], 1)


if __name__ == "__main__":
    unittest.main()
