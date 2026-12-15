import unittest

from sol_profit_exit import STEP, simulate


class ProfitExitTest(unittest.TestCase):
    def data(self):
        stamps = range(0, 13 * STEP, STEP)
        return {'start': 0, 'end': 12 * STEP, 'quantity_step': 0.01, 'min_quantity': 0.01,
                'spot': {t: 100.0 for t in stamps}, 'swap': {t: 100.0 for t in stamps},
                'mark': {t: 100.0 for t in stamps}, 'funding': {0: 0.0}}

    def test_flat_market_includes_unclosed_loss(self):
        result, ledger, curve = simulate(self.data())
        self.assertEqual(ledger, [])
        self.assertEqual(result['entries'], 1)
        self.assertLess(result['total_net_usdt'], 0)
        self.assertAlmostEqual(result['total_net_usdt'], result['open_net_after_exit_costs'])
        self.assertAlmostEqual(curve[-1]['equity_after_exit_costs'], 2000 + result['total_net_usdt'])

    def test_exit_is_delayed_and_can_lose(self):
        data = self.data()
        data['swap'][2 * STEP] = 99
        result, ledger, _ = simulate(data)
        self.assertEqual(ledger[0]['exit_ms'], 3 * STEP)
        self.assertLess(ledger[0]['net'], 0)
        self.assertEqual(result['closed_win_rate'], 0)

    def test_reentry_is_later_and_single_position(self):
        data = self.data()
        for t in (2 * STEP, 3 * STEP):
            data['swap'][t] = 99
        _, ledger, _ = simulate(data)
        self.assertEqual(ledger[0]['exit_ms'], 3 * STEP)
        result, _, _ = simulate(data)
        self.assertEqual(result['open_position']['entry_ms'], 4 * STEP)

    def test_positive_funding_paid_only_to_existing_position(self):
        data = self.data()
        data['funding'] = {0: 1, 2 * STEP: 0.01}
        result, ledger, _ = simulate(data)
        self.assertAlmostEqual(ledger[0]['funding'], ledger[0]['quantity'])
        self.assertEqual(ledger[0]['exit_ms'], 3 * STEP)
        self.assertEqual(result['all_positions_funding'], ledger[0]['funding'])

    def test_negative_funding_reduces_open_equity(self):
        data = self.data()
        baseline, _, _ = simulate(data)
        data['funding'][2 * STEP] = -0.001
        result, _, _ = simulate(data)
        self.assertLess(result['total_net_usdt'], baseline['total_net_usdt'])

    def test_settlement_boundary_defers_exit(self):
        data = self.data()
        for t in (2 * STEP, 3 * STEP, 4 * STEP):
            data['swap'][t] = 99
        data['funding'][3 * STEP] = 0
        _, ledger, _ = simulate(data)
        self.assertEqual(ledger[0]['exit_ms'], 4 * STEP)

    def test_no_future_prices_in_exit_decision(self):
        data = self.data()
        data['swap'][11 * STEP] = 1
        _, ledger, _ = simulate(data, end=10 * STEP)
        self.assertEqual(ledger, [])

    def test_no_fake_profit_if_pending_exit_at_end(self):
        data = self.data()
        data['swap'][12 * STEP] = 99
        result, ledger, _ = simulate(data)
        self.assertEqual(ledger, [])
        self.assertEqual(result['realized_net_usdt'], 0)
        self.assertIsNotNone(result['open_position'])

    def test_margin_diagnostic_detects_short_loss(self):
        data = self.data()
        data['mark'][2 * STEP] = 250
        result, _, _ = simulate(data)
        self.assertGreater(result['margin_proxy_breach_bars'], 0)

    def test_accounting_reconciles(self):
        result, _, _ = simulate(self.data())
        expected = result['all_positions_funding'] + result['all_positions_basis_pnl']
        expected -= result['all_positions_fees'] + result['all_positions_slippage']
        self.assertAlmostEqual(result['total_net_usdt'], expected)

    def test_stop_loss_signal_exits_after_delay(self):
        data = self.data()
        data['swap'][2 * STEP] = 99
        result, ledger, _ = simulate(data, target=1.0, stop_loss=-1.0)
        self.assertEqual(ledger[0]['exit_signal_reason'], 'stop_loss')
        self.assertEqual(ledger[0]['exit_ms'], 2 * STEP)
        self.assertGreaterEqual(result['closed'], 1)

    def test_profit_target_has_priority_when_stop_not_hit(self):
        data = self.data()
        data['swap'][2 * STEP] = 99
        result, ledger, _ = simulate(data, target=0.1, stop_loss=-5.0)
        self.assertEqual(ledger[0]['exit_signal_reason'], 'take_profit')
        self.assertGreater(ledger[0]['exit_signal_net'], 0.1)

    def test_max_hold_exits_when_thresholds_do_not_fire(self):
        result, ledger, _ = simulate(self.data(), target=100.0, stop_loss=-100.0, max_hold_hours=10 / 60)
        self.assertGreaterEqual(result['closed'], 1)
        self.assertEqual(ledger[0]['exit_signal_reason'], 'max_hold')


if __name__ == '__main__':
    unittest.main()
