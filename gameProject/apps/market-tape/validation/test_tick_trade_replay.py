import unittest

import numpy as np

from tick_trade_replay import DAY, MINUTE, replay


class TickTradeReplayTest(unittest.TestCase):
    def test_trade_by_trade_exit_uses_wall_clock_hold(self):
        minutes = np.arange(220, dtype=np.int64)
        ts = np.repeat(minutes * MINUTE, 2) + np.tile(np.array([10_000, 59_000]), len(minutes))
        price = 100.0 + np.maximum(minutes - 90, 0) * 0.02
        prices = np.repeat(price, 2)
        result = replay({"asset": "BTC", "ts": ts, "price": prices, "funding": {}},
                        target_pct=0.20, stop_pct=0.10, trend_max_hold=60, range_max_hold=30)
        self.assertGreater(result["count"], 0)
        self.assertTrue(all(row["hold_minutes"] <= 60 for row in result["ledger"]))

    def test_empty_window(self):
        ts = np.arange(100, dtype=np.int64) * MINUTE
        data = {"asset": "BTC", "ts": ts, "price": np.ones(100), "funding": {}}
        result = replay(data, start_ts=DAY)
        self.assertEqual(result["count"], 0)
        self.assertEqual(result["net_usdt"], 0.0)


if __name__ == "__main__":
    unittest.main()
