import unittest

from spot_grid_replay import replay


class SpotGridReplayTest(unittest.TestCase):
    def data(self):
        rows = []
        prices = [100, 100, 99, 98, 99, 100, 101, 100, 99, 100, 101]
        for i, price in enumerate(prices):
            rows.append((i, price, max(price, 101), min(price, 98), price))
        return {"asset": "BTC", "rows": rows}

    def test_crossings_create_buys_and_sells(self):
        result = replay(self.data(), grid_pct=1, levels_each_side=3, initial_usdt=10_000)
        self.assertGreater(result["buy_count"], 0)
        self.assertGreater(result["sell_count"], 0)
        self.assertGreater(result["fees_usdt"], 0)

    def test_empty_window_has_no_trades(self):
        result = replay(self.data(), start=100, end=101)
        self.assertEqual(result["count"], 0)
        self.assertEqual(result["net_usdt"], 0)


if __name__ == "__main__":
    unittest.main()
