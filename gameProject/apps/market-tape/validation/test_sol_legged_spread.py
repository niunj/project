import unittest

from sol_legged_spread import pair_result, replay
from sol_profit_exit import STEP


class LeggedSpreadTest(unittest.TestCase):
    def data(self):
        stamps = range(0, 10 * STEP, STEP)
        return {'start': 0, 'end': 9 * STEP, 'quantity_step': 0.01, 'min_quantity': 0.01,
                'spot': {t: 100.0 for t in stamps}, 'swap': {t: 100.0 for t in stamps},
                'mark': {t: 100.0 for t in stamps}, 'funding': {0: 0.0}}

    def test_flat_legged_pair_loses_four_leg_cost(self):
        result = pair_result(self.data(), 0, STEP, 3 * STEP, 1)
        self.assertLess(result['net'], 0)
        self.assertAlmostEqual(result['basis_pnl'], 0)
        self.assertGreater(result['fees'], 0)

    def test_direction_signs_basis_change(self):
        data = self.data()
        data['swap'][3 * STEP] = 101
        data['swap'][4 * STEP] = 99
        short_basis = pair_result(data, 0, STEP, 4 * STEP, 1)
        long_basis = pair_result(data, 0, STEP, 4 * STEP, -1)
        self.assertGreater(short_basis['basis_pnl'], 0)
        self.assertLess(long_basis['basis_pnl'], 0)

    def test_threshold_suppresses_small_changes(self):
        result = replay(self.data(), 10, 10, 5)
        self.assertEqual(result['count'], 0)
        self.assertIsNone(result['win_rate'])

    def test_missing_timestamp_is_skipped(self):
        data = self.data()
        del data['swap'][3 * STEP]
        result = replay(data, 10, 10, 0)
        self.assertTrue(all(row['second_ms'] != 3 * STEP for row in result['ledger']))


if __name__ == '__main__':
    unittest.main()
