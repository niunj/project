import unittest

from regime_switch_replay import MINUTE, replay


class RegimeSwitchReplayTest(unittest.TestCase):
    def data(self):
        times = [i * MINUTE for i in range(160)]
        prices = {t: 100.0 + (0.2 if i > 90 else 0.0) * (i - 90) for i, t in enumerate(times)}
        return {"asset": "BTC", "times": times, "spot": prices.copy(), "swap": prices.copy(), "funding": {}}

    def test_replay_reports_regimes_and_costs(self):
        result = replay(self.data())
        self.assertIn("trend", result["by_regime"])
        self.assertIn("range", result["by_regime"])
        self.assertGreaterEqual(result["fees_usdt"], 0)

    def test_empty_period_has_no_trade(self):
        result = replay(self.data(), start=200 * MINUTE)
        self.assertEqual(result["count"], 0)
        self.assertEqual(result["net_usdt"], 0)


if __name__ == "__main__":
    unittest.main()
