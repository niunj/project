import unittest

from sol_adaptive_hedge import hedged, replay, replay_conditional, standalone
from sol_profit_exit import STEP


class AdaptiveHedgeTest(unittest.TestCase):
    def data(self):
        stamps = range(0, 16 * STEP, STEP)
        return {'start': 0, 'end': 15 * STEP, 'quantity_step': 0.01, 'min_quantity': 0.01,
                'spot': {t: 100.0 for t in stamps}, 'swap': {t: 100.0 for t in stamps},
                'mark': {t: 100.0 for t in stamps}, 'funding': {0: 0.0}}

    def test_first_leg_flat_is_not_profitable_after_cost(self):
        result = standalone(self.data(), 0, 2 * STEP, 'spot_long', 1.0)
        self.assertLess(result['net'], 0)

    def test_hedge_cost_contains_four_legs(self):
        result = hedged(self.data(), 0, STEP, 3 * STEP, 'spot_long', 1.0)
        self.assertLess(result['net'], 0)
        self.assertGreater(result['fees'], 0)

    def test_losing_first_leg_opens_second_leg(self):
        result = replay(self.data(), 'spot_long', 10, standalone_target=0, pair_target=100, max_hold_hours=1)
        self.assertGreater(result['hedged_positions'], 0)
        self.assertEqual(result['first_leg_exits'], 0)

    def test_profitable_first_leg_skips_second_leg(self):
        data = self.data()
        for stamp in range(2 * STEP, 16 * STEP, STEP):
            data['spot'][stamp] = 100.0 + stamp / STEP
        result = replay(data, 'spot_long', 10, standalone_target=0, pair_target=100, max_hold_hours=1)
        self.assertGreater(result['first_leg_exits'], 0)
        self.assertEqual(result['hedged_positions'], 0)

    def test_forced_hedge_exit_is_counted(self):
        result = replay(self.data(), 'swap_short', 10, standalone_target=100, pair_target=100, max_hold_hours=1)
        self.assertGreater(result['forced_exits'], 0)
        self.assertLess(result['net_usdt'], 0)

    def test_second_leg_cost_does_not_use_hypothetical_first_exit(self):
        data = self.data()
        for stamp in range(2 * STEP, 16 * STEP, STEP):
            data['spot'][stamp] = 102.0
        result = replay(data, 'spot_long', 10, standalone_target=0, pair_target=100, max_hold_hours=1)
        self.assertGreater(result['first_leg_exits'], 0)

    def test_no_force_leaves_open_hedge_marked_at_end(self):
        result = replay(self.data(), 'spot_long', 10, standalone_target=0,
                        pair_target=100, max_hold_hours=1, force_exit=False)
        self.assertEqual(result['forced_exits'], 0)
        self.assertEqual(result['open_positions'], 1)
        self.assertEqual(result['realized_net_usdt'], 0)
        self.assertEqual(result['net_usdt'], result['open_net_usdt'])

    def test_force_exit_realizes_the_same_end_window(self):
        result = replay(self.data(), 'spot_long', 10, standalone_target=0,
                        pair_target=100, max_hold_hours=1, force_exit=True)
        self.assertGreater(result['forced_exits'], 0)
        self.assertEqual(result['open_positions'], 0)

    def test_conditional_profit_exits_without_second_leg(self):
        data = self.data()
        for stamp in range(STEP, 16 * STEP, STEP):
            data['spot'][stamp] = 100.5
        result = replay_conditional(data, 'spot_long', first_profit_pct=0.20,
                                    hedge_trigger_loss_pct=0.50,
                                    hedge_profit_pct=0.40, hedge_stop_loss_pct=1.0,
                                    max_hold_hours=1)
        self.assertGreater(result['first_leg_profit_exits'], 0)
        self.assertEqual(result['hedged_positions'], 0)

    def test_conditional_loss_opens_hedge_and_stop_closes_it(self):
        data = self.data()
        data['spot'][STEP] = 99.4
        data['swap'][STEP] = 99.4
        data['spot'][2 * STEP] = 98.5
        data['swap'][2 * STEP] = 98.5
        result = replay_conditional(data, 'spot_long', first_profit_pct=0.20,
                                    hedge_trigger_loss_pct=0.50,
                                    hedge_profit_pct=0.40, hedge_stop_loss_pct=0.30,
                                    max_hold_hours=1)
        self.assertGreater(result['hedged_positions'], 0)
        self.assertGreater(result['hedged_stop_exits'], 0)

    def test_conditional_cooldown_reduces_reentry_count(self):
        data = self.data()
        for stamp in range(STEP, 16 * STEP, STEP):
            data['spot'][stamp] = 100.5
        active = replay_conditional(data, 'spot_long', first_profit_pct=0.20,
                                    hedge_trigger_loss_pct=0.50,
                                    hedge_profit_pct=0.40, hedge_stop_loss_pct=1.0,
                                    max_hold_hours=1)
        paused = replay_conditional(data, 'spot_long', first_profit_pct=0.20,
                                    hedge_trigger_loss_pct=0.50,
                                    hedge_profit_pct=0.40, hedge_stop_loss_pct=1.0,
                                    max_hold_hours=1, cooldown_minutes=20)
        self.assertLess(paused['count'], active['count'])


if __name__ == '__main__':
    unittest.main()
