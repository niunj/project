#!/usr/bin/env python3
"""Relay the public OKX feeds used by Market Tape. Requires Python 3.10+ and aiohttp."""

from __future__ import annotations

import argparse
import asyncio
import ipaddress
import json
import re
import ssl
import time

import aiohttp
from aiohttp import web


REST_ORIGIN = "https://openapi.okx.com"
WS_ORIGIN = "wss://ws.okx.com"
INSTRUMENTS = "/api/v5/public/instruments"
PUBLIC_TIME = "/api/v5/public/time"
TICKER = "/api/v5/market/ticker"
RECENT_TRADES = "/api/v5/market/trades"
HISTORY_TRADES = "/api/v5/market/history-trades"
WS_CHANNELS = {"/ws/v5/public": ("bbo-tbt", "option-trades"), "/ws/v5/business": ("trades-all",)}
REST_PATHS = (INSTRUMENTS, PUBLIC_TIME, TICKER, RECENT_TRADES, HISTORY_TRADES)
SPOT = re.compile(r"[A-Z0-9]{1,20}-[A-Z0-9]{1,20}", re.ASCII)
SWAP = re.compile(r"[A-Z0-9]{1,20}-(?:USDT|USDC|USD_UM)-SWAP", re.ASCII)
FUTURES = re.compile(r"[A-Z0-9]{1,20}-(?:USDT|USDC|USD_UM|USD_UM_XPERP)-[0-9]{6}", re.ASCII)
OPTION = re.compile(r"[A-Z0-9]{1,20}-(?:USD|USD_UM|USDT)-[0-9]{6}-[0-9]{1,12}(?:\.[0-9]{1,8})?-[CP]", re.ASCII)
OPTION_FAMILY = re.compile(r"[A-Z0-9]{1,20}-(?:USD|USD_UM|USDT)", re.ASCII)
SYMBOLS = {"SPOT": SPOT, "SWAP": SWAP, "FUTURES": FUTURES, "OPTION": OPTION}
POSITIVE_INTEGER = re.compile(r"[1-9][0-9]{0,31}", re.ASCII)
MAX_REST_BYTES = 4 * 1024 * 1024
MAX_REST_CONNECTIONS = 8
MAX_WS_CONNECTIONS = 16
IO_TIMEOUT = 8.0
WRITE_TIMEOUT = 5.0


class RateLimit:
    def __init__(self, per_second: float, burst: int) -> None:
        self.per_second = per_second
        self.burst = burst
        self.available = float(burst)
        self.updated = time.monotonic()

    def take(self) -> bool:
        now = time.monotonic()
        self.available = min(self.burst, self.available + (now - self.updated) * self.per_second)
        self.updated = now
        if self.available < 1:
            return False
        self.available -= 1
        return True


def error(status: int, message: str) -> web.Response:
    headers = {"Cache-Control": "no-store", "X-Content-Type-Options": "nosniff"}
    if status == 429:
        headers["Retry-After"] = "1"
    return web.json_response({"code": "relay_error", "msg": message, "data": []}, status=status, headers=headers)


def rest_params(request: web.Request) -> dict[str, str] | None:
    query = request.query
    if request.can_read_body or len(query) != len(set(query)):
        return None
    params = dict(query)
    path = request.path
    if path == PUBLIC_TIME:
        return params if not params else None
    symbol = params.get("instId", "")
    if path == INSTRUMENTS:
        product = params.get("instType", "")
        if product == "OPTION":
            family = params.get("instFamily", "")
            if (not OPTION_FAMILY.fullmatch(family)
                    or set(params) not in ({"instType", "instFamily"}, {"instType", "instFamily", "instId"})):
                return None
            if "instId" in params and (not OPTION.fullmatch(symbol) or not symbol.startswith(family + "-")):
                return None
            return params
        if product in SYMBOLS and set(params) == {"instType"}:
            return params
        if product in SYMBOLS and set(params) == {"instType", "instId"} and SYMBOLS[product].fullmatch(symbol):
            return params
        return None
    if not any(pattern.fullmatch(symbol) for pattern in SYMBOLS.values()):
        return None
    if path == TICKER:
        return params if set(params) == {"instId"} else None
    if path == RECENT_TRADES and set(params) in ({"instId"}, {"instId", "limit"}):
        limit = params.get("limit", "100")
        return params if POSITIVE_INTEGER.fullmatch(limit) and int(limit) <= 500 else None
    if (path == HISTORY_TRADES and set(params) == {"instId", "type", "limit", "after"}
            and params["type"] == "1" and POSITIVE_INTEGER.fullmatch(params["after"])
            and POSITIVE_INTEGER.fullmatch(params["limit"]) and int(params["limit"]) <= 100):
        return params
    return None


def subscribe_message(message: aiohttp.WSMessage, channels: tuple[str, ...]) -> dict | None:
    if message.type != aiohttp.WSMsgType.TEXT:
        return None
    try:
        payload = json.loads(message.data)
    except (ValueError, RecursionError):
        return None
    if not isinstance(payload, dict) or set(payload) != {"op", "args"} or payload["op"] != "subscribe":
        return None
    args = payload["args"]
    if not isinstance(args, list) or len(args) != 1 or not isinstance(args[0], dict):
        return None
    arg = args[0]
    channel = arg.get("channel")
    symbol = arg.get("instId")
    if channel not in channels or not isinstance(symbol, str):
        return None
    if channel == "option-trades":
        if set(arg) != {"channel", "instType", "instId"} or arg["instType"] != "OPTION" or not OPTION.fullmatch(symbol):
            return None
    elif set(arg) != {"channel", "instId"} or not any(pattern.fullmatch(symbol) for pattern in SYMBOLS.values()):
        return None
    return {"op": "subscribe", "args": [arg]}


async def block_redirect(_session, _context, response) -> None:
    response.response.close()
    raise aiohttp.ClientError("The relay does not follow upstream redirects")


class Relay:
    def __init__(self) -> None:
        self.rest_rate = RateLimit(5.0, 5)
        self.ws_rate = RateLimit(1.5, 2)
        self.rest_count = 0
        self.websockets: set[web.WebSocketResponse] = set()

    async def client_context(self, _app: web.Application):
        trace = aiohttp.TraceConfig()
        trace.on_request_redirect.append(block_redirect)
        connector = aiohttp.TCPConnector(
            ssl=ssl.create_default_context(), limit=MAX_REST_CONNECTIONS + MAX_WS_CONNECTIONS,
        )
        async with aiohttp.ClientSession(
            connector=connector, cookie_jar=aiohttp.DummyCookieJar(), trust_env=False,
            trace_configs=[trace], headers={"Accept": "application/json", "Cache-Control": "no-cache"},
        ) as client:
            self.client = client
            yield

    async def shutdown(self, _app: web.Application) -> None:
        await asyncio.gather(*(ws.close(code=1001) for ws in tuple(self.websockets)), return_exceptions=True)

    async def rest(self, request: web.Request) -> web.Response:
        params = rest_params(request)
        if params is None:
            return error(400, "Unsupported public market data parameters")
        if self.rest_count >= MAX_REST_CONNECTIONS or not self.rest_rate.take():
            return error(429, "Relay REST limit reached")
        self.rest_count += 1
        try:
            async with self.client.get(
                REST_ORIGIN + request.path, params=params, allow_redirects=False,
                timeout=aiohttp.ClientTimeout(total=IO_TIMEOUT),
            ) as upstream:
                if (upstream.content_type != "application/json"
                        or not (200 <= upstream.status < 300 or 400 <= upstream.status < 600)):
                    return error(502, "Unexpected OKX REST response")
                if upstream.content_length is not None and upstream.content_length > MAX_REST_BYTES:
                    return error(502, "OKX REST response exceeds the relay size limit")
                body = bytearray()
                async for chunk in upstream.content.iter_chunked(32 * 1024):
                    body.extend(chunk)
                    if len(body) > MAX_REST_BYTES:
                        return error(502, "OKX REST response exceeds the relay size limit")
                return web.Response(
                    body=bytes(body), status=upstream.status, content_type="application/json",
                    headers={"Cache-Control": "no-store", "X-Content-Type-Options": "nosniff"},
                )
        except asyncio.TimeoutError:
            return error(504, "Timed out connecting to OKX REST")
        except aiohttp.ClientError:
            return error(502, "Could not reach OKX REST")
        finally:
            self.rest_count -= 1

    async def websocket(self, request: web.Request) -> web.StreamResponse:
        downstream = web.WebSocketResponse(max_msg_size=4096, heartbeat=25, compress=False)
        if request.query or request.can_read_body or not downstream.can_prepare(request).ok:
            return error(400, "Expected a public market data WebSocket upgrade")
        if len(self.websockets) >= MAX_WS_CONNECTIONS:
            return error(429, "Relay WebSocket limit reached")
        self.websockets.add(downstream)
        try:
            await downstream.prepare(request)
            message = await downstream.receive(timeout=IO_TIMEOUT)
            subscription = subscribe_message(message, WS_CHANNELS[request.path])
            if subscription is None:
                await downstream.close(code=1008, message=b"Only one allowed public subscription per socket")
                return downstream
            if not self.ws_rate.take():
                await downstream.close(code=1013, message=b"Relay WebSocket rate limit reached")
                return downstream
            upstream = await asyncio.wait_for(
                self.client.ws_connect(WS_ORIGIN + request.path, max_msg_size=MAX_REST_BYTES),
                timeout=IO_TIMEOUT,
            )
            async with upstream:
                await asyncio.wait_for(upstream.send_json(subscription), timeout=WRITE_TIMEOUT)
                await bridge_websockets(downstream, upstream)
        except asyncio.TimeoutError:
            await downstream.close(code=1013, message=b"Market data connection timed out")
        except (aiohttp.ClientError, OSError):
            await downstream.close(code=1013, message=b"Could not reach OKX WebSocket")
        finally:
            self.websockets.discard(downstream)
            await downstream.close()
        return downstream


async def relay_market_data(upstream, downstream) -> None:
    async for message in upstream:
        if message.type != aiohttp.WSMsgType.TEXT:
            break
        await asyncio.wait_for(downstream.send_str(message.data), timeout=WRITE_TIMEOUT)


async def relay_pings(downstream, upstream) -> None:
    pings = RateLimit(0.5, 2)
    async for message in downstream:
        if message.type != aiohttp.WSMsgType.TEXT or message.data != "ping" or not pings.take():
            await downstream.close(code=1008, message=b"Only keepalive ping is accepted after subscribing")
            return
        await asyncio.wait_for(upstream.send_str("ping"), timeout=WRITE_TIMEOUT)


async def bridge_websockets(downstream, upstream) -> None:
    tasks = {
        asyncio.create_task(relay_market_data(upstream, downstream)),
        asyncio.create_task(relay_pings(downstream, upstream)),
    }
    try:
        finished, _pending = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
        for task in finished:
            task.result()
    finally:
        for task in tasks:
            task.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)


def create_app() -> web.Application:
    relay = Relay()
    app = web.Application(client_max_size=4096)
    app.cleanup_ctx.append(relay.client_context)
    app.on_shutdown.append(relay.shutdown)
    for path in REST_PATHS:
        app.router.add_get(path, relay.rest, allow_head=False)
    for path in WS_CHANNELS:
        app.router.add_get(path, relay.websocket, allow_head=False)
    return app


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1", help="bind address (default: 127.0.0.1)")
    parser.add_argument("--port", type=int, default=8787)
    parser.add_argument("--cert", help="PEM certificate and TLS chain")
    parser.add_argument("--key", help="private PEM key for --cert")
    options = parser.parse_args()
    if not 1 <= options.port <= 65535:
        parser.error("--port must be between 1 and 65535")
    if bool(options.cert) != bool(options.key):
        parser.error("--cert and --key must be set together")
    tls = None
    if options.cert:
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.minimum_version = ssl.TLSVersion.TLSv1_2
        tls.load_cert_chain(options.cert, options.key)
    else:
        if options.host == "localhost":
            options.host = "127.0.0.1"
        try:
            loopback = ipaddress.ip_address(options.host).is_loopback
        except ValueError:
            loopback = False
        if not loopback:
            parser.error("TLS is required for a non-loopback bind address")
    web.run_app(create_app(), host=options.host, port=options.port, ssl_context=tls,
                access_log=None, backlog=64, keepalive_timeout=15, shutdown_timeout=10,
                handler_cancellation=True)


if __name__ == "__main__":
    main()
