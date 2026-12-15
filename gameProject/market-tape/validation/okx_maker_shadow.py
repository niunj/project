#!/usr/bin/env python3
"""Read-only OKX BBO/trade shadow matcher for a maker inventory strategy."""
from __future__ import annotations

import argparse
import asyncio
import json
import math
import time
from dataclasses import dataclass, field

import aiohttp

PUBLIC_WS = "wss://ws.okx.com:443/ws/v5/public"
BUSINESS_WS = "wss://ws.okx.com:443/ws/v5/business"


@dataclass
class Quote:
    bid: float = 0.0
    ask: float = 0.0
    bid_size: float = 0.0
    ask_size: float = 0.0
    ts_ms: int = 0


@dataclass
class SymbolState:
    symbol: str
    quote: Quote = field(default_factory=Quote)
    cash: float = 0.0
    inventory: float = 0.0
    fills: int = 0
    buy_fills: int = 0
    sell_fills: int = 0
    fees: float = 0.0
    last_trade_ms: int = 0
    book_updates: int = 0
    trade_updates: int = 0


class ShadowMaker:
    def __init__(self, symbols, notional=100.0, max_inventory_notional=200.0,
                 maker_fee=0.0002, min_spread_bp=5.0, quote_stale_ms=1_000):
        self.states = {symbol: SymbolState(symbol) for symbol in symbols}
        self.notional = notional
        self.max_inventory_notional = max_inventory_notional
        self.maker_fee = maker_fee
        self.min_spread_bp = min_spread_bp
        self.quote_stale_ms = quote_stale_ms

    def on_book(self, item: dict) -> None:
        symbol = item.get("instId")
        if symbol not in self.states or not item.get("bids") or not item.get("asks"):
            return
        bid, bid_size = float(item["bids"][0][0]), float(item["bids"][0][1])
        ask, ask_size = float(item["asks"][0][0]), float(item["asks"][0][1])
        ts = int(item.get("ts", 0))
        if not all(math.isfinite(x) and x > 0 for x in (bid, ask, bid_size, ask_size)) or ask <= bid:
            return
        state = self.states[symbol]
        state.quote = Quote(bid, ask, bid_size, ask_size, ts)
        state.book_updates += 1

    def _fill(self, state: SymbolState, side: str, price: float, now_ms: int) -> None:
        mid = (state.quote.bid + state.quote.ask) * 0.5
        spread_bp = (state.quote.ask - state.quote.bid) / mid * 10_000 if mid > 0 else 0.0
        if (mid <= 0 or spread_bp < self.min_spread_bp
                or now_ms - state.quote.ts_ms > self.quote_stale_ms):
            return
        qty = self.notional / mid
        inventory_notional = abs(state.inventory * mid)
        if side == "buy" and state.inventory + qty > self.max_inventory_notional / mid:
            return
        if side == "sell" and state.inventory - qty < -self.max_inventory_notional / mid:
            return
        fee = qty * price * self.maker_fee
        state.cash += -qty * price - fee if side == "buy" else qty * price - fee
        state.fees += fee
        state.inventory += qty if side == "buy" else -qty
        state.fills += 1
        state.buy_fills += side == "buy"
        state.sell_fills += side == "sell"

    def on_trade(self, item: dict) -> None:
        symbol = item.get("instId")
        if symbol not in self.states:
            return
        state = self.states[symbol]
        state.trade_updates += 1
        now_ms = int(item.get("ts", 0))
        state.last_trade_ms = now_ms
        if not state.quote.bid or not state.quote.ask:
            return
        price = float(item.get("px", 0))
        side = item.get("side")
        if not math.isfinite(price) or price <= 0:
            return
        # A sell aggressor can fill our bid; a buy aggressor can fill our ask.
        if side == "sell" and price <= state.quote.bid:
            self._fill(state, "buy", state.quote.bid, now_ms)
        elif side == "buy" and price >= state.quote.ask:
            self._fill(state, "sell", state.quote.ask, now_ms)

    def summary(self) -> dict:
        output = []
        for state in self.states.values():
            mid = (state.quote.bid + state.quote.ask) * 0.5
            equity = state.cash + state.inventory * mid if mid > 0 else state.cash
            spread_bp = (state.quote.ask - state.quote.bid) / mid * 10_000 if mid > 0 else None
            output.append({"symbol": state.symbol, "fills": state.fills,
                           "buy_fills": state.buy_fills, "sell_fills": state.sell_fills,
                           "book_updates": state.book_updates, "trade_updates": state.trade_updates,
                           "inventory": state.inventory, "inventory_notional": state.inventory * mid,
                           "cash": state.cash, "fees": state.fees,
                           "mark_to_market_equity": equity, "spread_bp": spread_bp})
        return output


async def consume(url: str, channel: str, symbols: tuple[str, ...], maker: ShadowMaker) -> None:
    args = [{"channel": channel, "instId": symbol} for symbol in symbols]
    async with aiohttp.ClientSession(trust_env=False) as session:
        async with session.ws_connect(url, heartbeat=20, autoping=True, receive_timeout=10) as ws:
            await ws.send_json({"op": "subscribe", "args": args})
            async for message in ws:
                if message.type != aiohttp.WSMsgType.TEXT:
                    continue
                payload = json.loads(message.data)
                for item in payload.get("data", []):
                    if channel in ("bbo-tbt", "books5"):
                        maker.on_book(item)
                    elif channel == "trades-all":
                        maker.on_trade(item)


async def run(symbols: tuple[str, ...], seconds: int, book_channel="books5", **kwargs) -> dict:
    maker = ShadowMaker(symbols, **kwargs)
    tasks = [asyncio.create_task(consume(PUBLIC_WS, book_channel, symbols, maker)),
             asyncio.create_task(consume(BUSINESS_WS, "trades-all", symbols, maker))]
    try:
        await asyncio.sleep(seconds)
    finally:
        for task in tasks:
            task.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)
    return {"seconds": seconds, "symbols": symbols, "maker_fee": maker.maker_fee,
            "notional_per_quote": maker.notional,
            "max_inventory_notional": maker.max_inventory_notional,
            "min_spread_bp": maker.min_spread_bp, "book_channel": book_channel, "results": maker.summary(),
            "fill_model": "optimistic top-of-book touch, no queue priority or partial-fill model",
            "live_orders": False}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seconds", type=int, default=60)
    parser.add_argument("--symbols", default="BTC-USDT-SWAP,ETH-USDT-SWAP,SOL-USDT-SWAP,ETC-USDT-SWAP,XRP-USDT-SWAP,DOGE-USDT-SWAP")
    parser.add_argument("--maker-fee", type=float, default=0.0002)
    parser.add_argument("--notional", type=float, default=100.0)
    parser.add_argument("--max-inventory", type=float, default=200.0)
    parser.add_argument("--min-spread-bp", type=float, default=5.0)
    parser.add_argument("--book-channel", default="books5", choices=("books5", "bbo-tbt"))
    parser.add_argument("--out", type=str, required=True)
    args = parser.parse_args()
    symbols = tuple(dict.fromkeys(symbol.strip().upper() for symbol in args.symbols.split(",") if symbol.strip()))
    report = asyncio.run(run(symbols, args.seconds, maker_fee=args.maker_fee,
                             notional=args.notional, max_inventory_notional=args.max_inventory,
                             min_spread_bp=args.min_spread_bp,
                             book_channel=args.book_channel))
    with open(args.out, "w", encoding="utf-8") as stream:
        json.dump(report, stream, indent=2)
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
