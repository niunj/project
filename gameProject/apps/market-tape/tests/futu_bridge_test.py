import importlib.util
import io
import json
from pathlib import Path
import sys
from types import SimpleNamespace
import unittest
from unittest.mock import patch

bridge_path = Path(__file__).resolve().parents[1] / "data" / "futu_bridge.py"
spec = importlib.util.spec_from_file_location("market_tape_futu", bridge_path)
bridge = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bridge)
SYMBOL = "SH.600519"


def record(**fields):
    return SimpleNamespace(**({"time": "2026-12-07 09:30:00:123456789", "price": 1500.10,
                               "sequence": 2**54 + 1, "volume": 100, "code": SYMBOL,
                               "ticker_direction": "BUY"} | fields))


class Rows(list):
    def itertuples(self, index):
        assert not index
        yield from self


class FixtureHandler:
    def on_recv_rsp(self, response):
        return 0, response


class FixtureConnection:
    def __enter__(self):
        return self

    def __exit__(self, *_):
        return False


class FixtureQuoteContext:
    def __init__(self, host, port):
        assert host == "127.0.0.1"
        assert port == 11111
        self.handlers = {}
        self.initial = True
        self.closed = False

    def get_global_state(self):
        logged_in = self.initial
        self.initial = False
        return 0, {"qot_logined": logged_in}

    def set_handler(self, handler):
        self.handlers[type(handler).__name__] = handler

    def subscribe(self, codes, kind, *, is_first_push, subscribe_push):
        assert codes == [SYMBOL]
        assert not is_first_push
        assert subscribe_push
        self.handlers[kind[0]].on_recv_rsp(
            Rows([record()]) if kind == ["Ticker"] else {"code": SYMBOL, "Bid": [(1499, 100)], "Ask": [(1500, 500)]}
        )
        return 0, None

    def get_rt_ticker(self, code, num):
        assert code == SYMBOL and num == 1000
        return 0, Rows([record(), record(sequence=2, time="2026-12-07 09:29:59", ticker_direction="SELL")])

    def close(self):
        self.closed = True


class FutuBridgeTest(unittest.TestCase):
    def test_fields(self):
        self.assertEqual(bridge.event_time("2026-12-07 09:30:00:123456789"), (1796607000123, 456789))
        self.assertEqual(bridge.event_time("2026-12-07 09:30:00.123456789"), (1796607000123, 456789))
        self.assertEqual(bridge.event_time("2026-12-07 09:30:00"), (1796607000000, 0))
        self.assertIsNone(bridge.event_time("2026-02-30 09:30:00"))
        self.assertTrue(bridge.trade_row(record(), SYMBOL, "live")["id"].endswith(str(2**54 + 1)))
        self.assertEqual(bridge.trade_row(record(), SYMBOL, "live")["trade_id"], str(2**54 + 1))
        self.assertEqual(bridge.trade_row(record(), SYMBOL, "live")["side"], 1)
        self.assertFalse(bridge.trade_row(record(ticker_direction="NEUTRAL"), SYMBOL, "live")["infer_side"])
        self.assertIsNone(bridge.trade_row(record(price=float("nan")), SYMBOL, "live"))
        self.assertIsNone(bridge.trade_row(record(code="SZ.000001"), SYMBOL, "live"))
        quote = bridge.book_row({"code": SYMBOL, "Bid": [(10.5, 100)], "Ask": []}, SYMBOL, 12)
        self.assertEqual((quote["bid"], quote["ask"], quote["ts"], quote["time_basis"]), (10.5, 0, 12, "received"))
        self.assertFalse(quote["inference_eligible"])

    def test_sdk_contract(self):
        context = FixtureQuoteContext("127.0.0.1", 11111)
        sdk = SimpleNamespace(RET_OK=0, SubType=SimpleNamespace(TICKER="Ticker", ORDER_BOOK="OrderBook"),
                              TickerHandlerBase=FixtureHandler, OrderBookHandlerBase=FixtureHandler,
                              OpenQuoteContext=lambda **_: context)
        output = io.StringIO()
        with (patch.dict(sys.modules, {"futu": sdk}),
              patch.object(bridge.socket, "create_connection", return_value=FixtureConnection()) as probe,
              patch.object(bridge.time, "sleep")):
            self.assertEqual(bridge.run(11111, SYMBOL, bridge.Pipe(output)), 1)
            probe.assert_called_once_with(("127.0.0.1", 11111), timeout=3)
        self.assertTrue(context.closed)
        events = [json.loads(line) for line in output.getvalue().splitlines()]
        self.assertEqual([event["event"] for event in events],
                         ["trades", "quote", "ready", "trades", "history", "error"])
        self.assertEqual([row["side"] for row in events[3]["data"]], [-1, 1])
        self.assertEqual(events[0]["data"][0]["id"], events[3]["data"][1]["id"])
        self.assertTrue(events[2]["book"])
        self.assertEqual(events[4]["count"], 2)
        self.assertTrue(events[5]["retry"])

    def test_order_book_only_subscription(self):
        class BookContext(FixtureQuoteContext):
            def subscribe(self, codes, kind, *, is_first_push, subscribe_push):
                self.request = codes, kind, is_first_push, subscribe_push
                self.handlers["OrderBook"].on_recv_rsp(
                    {"code": SYMBOL, "Bid": [(1499, 100)], "Ask": [(1500, 500)]}
                )
                return 0, None

            def get_rt_ticker(self, code, num):
                raise AssertionError("Quote monitoring must not request historical trades")

        context = BookContext("127.0.0.1", 11111)
        sdk = SimpleNamespace(RET_OK=0, SubType=SimpleNamespace(TICKER="Ticker", ORDER_BOOK="OrderBook"),
                              TickerHandlerBase=FixtureHandler, OrderBookHandlerBase=FixtureHandler,
                              OpenQuoteContext=lambda **_: context)
        output = io.StringIO()
        with (patch.dict(sys.modules, {"futu": sdk}),
              patch.object(bridge.socket, "create_connection", return_value=FixtureConnection()),
              patch.object(bridge.time, "sleep")):
            self.assertEqual(bridge.run(11111, SYMBOL, bridge.Pipe(output), quotes_only=True), 1)
        self.assertEqual(context.request, ([SYMBOL], ["OrderBook"], True, True))
        self.assertEqual(list(context.handlers), ["OrderBook"])
        events = [json.loads(line) for line in output.getvalue().splitlines()]
        self.assertEqual([event["event"] for event in events], ["quote", "ready", "error"])


if __name__ == "__main__":
    unittest.main()
