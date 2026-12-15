import unittest

from okx_maker_shadow import ShadowMaker


class MakerShadowTest(unittest.TestCase):
    def test_sell_trade_fills_bid_and_buy_trade_fills_ask(self):
        maker = ShadowMaker(("BTC-USDT-SWAP",), notional=100, max_inventory_notional=200,
                            maker_fee=0.0002, min_spread_bp=1)
        maker.on_book({"instId": "BTC-USDT-SWAP", "bids": [[100, 10]], "asks": [[101, 10]], "ts": 1_000})
        maker.on_trade({"instId": "BTC-USDT-SWAP", "side": "sell", "px": "100", "ts": 1_100})
        maker.on_trade({"instId": "BTC-USDT-SWAP", "side": "buy", "px": "101", "ts": 1_200})
        result = maker.summary()[0]
        self.assertEqual(result["fills"], 2)
        self.assertAlmostEqual(result["inventory"], 0.0)
        self.assertGreater(result["fees"], 0)
        self.assertGreater(result["mark_to_market_equity"], 0)

    def test_tight_spread_is_not_quoted(self):
        maker = ShadowMaker(("BTC-USDT-SWAP",), min_spread_bp=5)
        maker.on_book({"instId": "BTC-USDT-SWAP", "bids": [[100, 10]], "asks": [[100.01, 10]], "ts": 1_000})
        maker.on_trade({"instId": "BTC-USDT-SWAP", "side": "sell", "px": "100", "ts": 1_100})
        self.assertEqual(maker.summary()[0]["fills"], 0)


if __name__ == "__main__":
    unittest.main()
