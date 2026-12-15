import unittest

from carry_arbitrage import MINUTE, expected_funding, net_result, replay, settled_funding, summary


class CarryArbitrageTest(unittest.TestCase):
    def fixture(self):
        return {"asset": "BTC", "requested_start": 0, "requested_end": 20 * MINUTE,
                "spot": [[str(t * MINUTE), "100"] for t in range(20)],
                "swap": [[str(t * MINUTE), "101"] for t in range(20)],
                "funding": [{"fundingTime": str(t * MINUTE), "realizedRate": "0.001"}
                            for t in (-10, 0, 10, 20)]}

    def test_equal_quantity_hedges_common_price_change(self):
        result = net_result(10, 100, 101, 110, 111, 0, 0, 0, 0)
        self.assertEqual(result["net"], 0)

    def test_basis_widening_loses(self):
        self.assertEqual(net_result(10, 100, 101, 100, 103, 0, 0, 0, 0)["net"], -20)

    def test_four_leg_cost(self):
        result = net_result(10, 100, 100, 100, 100, 0)
        self.assertAlmostEqual(result["fees"], 3)
        self.assertAlmostEqual(result["slippage"], 0.8)
        self.assertAlmostEqual(result["net"], -3.8)

    def test_funding_can_be_a_payment(self):
        self.assertEqual(net_result(1, 100, 100, 100, 100, -2, 0, 0, 0)["net"], -2)

    def test_no_future_funding_in_entry_rule(self):
        past = [(0, 0.001), (10, 0.001)]
        self.assertEqual(expected_funding(past + [(20, 1)], 11, 12, 22), 0.001)

    def test_stale_funding_schedule_abstains(self):
        self.assertEqual(expected_funding([(0, 1), (10, 1)], 30, 31, 41), 0)

    def test_unsettled_rate_is_ignored(self):
        self.assertEqual(settled_funding([{"fundingTime": "10", "realizedRate": "", "fundingRate": "1"}]), [])

    def test_conflicting_funding_rejected(self):
        with self.assertRaises(ValueError):
            settled_funding([{"fundingTime": "10", "realizedRate": str(x)} for x in (1, 2)])

    def test_bad_prices_rejected(self):
        for price in (float("nan"), float("inf"), 0, -1):
            with self.assertRaises(ValueError):
                net_result(1, price, 100, 100, 100, 0)

    def test_missing_candle_excludes_window(self):
        data = self.fixture()
        data["spot"] = [row for row in data["spot"] if int(row[0]) != 2 * MINUTE]
        rows, excluded = replay(data, 5, 0.0002)
        self.assertEqual(excluded, 1)
        self.assertTrue(all(row["entry_ms"] != MINUTE for row in rows))

    def test_no_funding_for_non_settlement_window(self):
        rows, _ = replay(self.fixture(), 5, 0)
        self.assertEqual(rows[0]["funding_pnl"], 0)
        self.assertAlmostEqual(rows[1]["funding_pnl"], 1.01)
        self.assertTrue(all(not row["selected"] for row in rows))

    def test_entry_gate_uses_all_four_fill_costs(self):
        rows, _ = replay(self.fixture(), 5, 0.0002)
        self.assertTrue(all(row["cost_hurdle_bp"] == 38.0 for row in rows))
        self.assertTrue(all(row["expected_edge_bp"] < 0 for row in rows))

    def test_lower_fee_tier_can_change_entry_gate_without_lookahead(self):
        rows, _ = replay(self.fixture(), 5, 0.0, spot_fee=0.0, swap_fee=0.0)
        self.assertTrue(all(row["cost_hurdle_bp"] == 0 for row in rows))
        self.assertEqual(rows[1]["selected"], True)

    def test_maker_fee_lowers_cost_hurdle(self):
        rows, _ = replay(self.fixture(), 5, 0.0002, spot_fee=0.0008, swap_fee=0.0002)
        self.assertTrue(all(row["cost_hurdle_bp"] == 28.0 for row in rows))

    def test_negative_basis_does_not_add_edge(self):
        data = self.fixture()
        data["swap"] = [[stamp, "95"] for stamp, _ in data["swap"]]
        rows, _ = replay(data, 5, 0.0, spot_fee=0.0, swap_fee=0.0, basis_convergence=True)
        self.assertTrue(all(row["basis_edge_to_zero_bp"] == 0.0 for row in rows))
        self.assertTrue(all(row["basis_entry_bp"] < 0 for row in rows))

    def test_basis_gate_requires_positive_basis_above_cost_and_margin(self):
        data = self.fixture()
        data["swap"] = [[stamp, "100"] for stamp, _ in data["swap"]]
        rows, _ = replay(data, 5, 0.0002, basis_convergence=True, safety_margin=0.0005)
        self.assertTrue(all(row["basis_convergence_gate"] for row in rows))
        self.assertTrue(all(not row["selected"] for row in rows))
        data["swap"] = [[stamp, "105"] for stamp, _ in data["swap"]]
        rows, _ = replay(data, 5, 0.0002, basis_convergence=True, safety_margin=0.0)
        self.assertTrue(any(row["selected"] for row in rows))

    def test_no_fake_win_rate_without_trades(self):
        self.assertIsNone(summary([])["win_rate"])

    def test_entry_delay_and_nonoverlap(self):
        rows, _ = replay(self.fixture(), 5, 0)
        self.assertEqual(rows[0]["entry_ms"], MINUTE)
        self.assertTrue(all(b["entry_ms"] > a["exit_ms"] for a, b in zip(rows, rows[1:])))

    def test_exact_settlement_boundary_excluded(self):
        data = self.fixture()
        data["funding"].append({"fundingTime": str(MINUTE), "realizedRate": "0.1"})
        rows, excluded = replay(data, 5, 0)
        self.assertEqual(excluded, 1)
        self.assertTrue(all(row["entry_ms"] != MINUTE for row in rows))

    def test_stress_cost_cannot_increase_profit(self):
        base, _ = replay(self.fixture(), 5, 0.0002)
        stress, _ = replay(self.fixture(), 5, 0.0005)
        self.assertTrue(all(b["net"] < a["net"] for a, b in zip(base, stress)))

    def test_funding_coverage_required(self):
        data = self.fixture()
        data["funding"] = []
        rows, excluded = replay(data, 5, 0)
        self.assertEqual(rows, [])
        self.assertGreater(excluded, 0)


if __name__ == "__main__":
    unittest.main()
