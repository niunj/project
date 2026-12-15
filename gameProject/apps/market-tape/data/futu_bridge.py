"""Emit Futu OpenD A-share quotes and executions over a local process pipe."""

import argparse
from datetime import datetime, timedelta, timezone
import json
import math
import re
import socket
import sys
import threading
import time

BEIJING = timezone(timedelta(hours=8))
EPOCH = datetime(1970, 1, 1, tzinfo=timezone.utc)
TIMESTAMP = re.compile(r"^(\d{4}-\d{2}-\d{2})[ T](\d\d:\d\d:\d\d)(?:[.:](\d{1,9}))?$")
SYMBOL = re.compile(r"^(SH|SZ)\.\d{6}$")
HISTORY_LIMIT = 1000
SIDE = {"BUY": 1, "SELL": -1}


def event_time(text):
    match = TIMESTAMP.fullmatch(str(text))
    if match is None:
        return None
    date, clock, fraction = match.groups()
    try:
        delta = datetime.fromisoformat(f"{date}T{clock}").replace(tzinfo=BEIJING) - EPOCH
    except ValueError:
        return None
    nanos = int((fraction or "").ljust(9, "0"))
    seconds = delta.days * 86400 + delta.seconds
    return seconds * 1000 + nanos // 1_000_000, nanos % 1_000_000


def trade_row(row, code, source):
    try:
        stamp = event_time(row.time)
        price = float(row.price)
        size = float(row.volume)
        sequence = int(row.sequence)
        direction = str(row.ticker_direction).upper()
        if (row.code != code or not stamp or stamp[0] <= 0 or sequence < 0
                or not (0 < price < math.inf and 0 < size < math.inf)):
            return None
    except (AttributeError, TypeError, ValueError, OverflowError):
        return None
    day = str(row.time)[:10]
    return {"ts": stamp[0], "sub_ms": stamp[1], "price": price, "size": size,
            "id": f"{code}:{day}:{sequence}", "trade_id": str(sequence) if sequence > 0 else "",
            "side": SIDE.get(direction, 0),
            "infer_side": direction != "NEUTRAL", "source": source}


def book_row(data, code, received_ms):
    if data.get("code") != code:
        return None
    bid, ask, bid_size, ask_size = 0.0, 0.0, 0.0, 0.0
    try:
        if data.get("Bid"):
            bid, bid_size = map(float, data["Bid"][0][:2])
        if data.get("Ask"):
            ask, ask_size = map(float, data["Ask"][0][:2])
    except (IndexError, TypeError, ValueError, OverflowError):
        return None
    if not all(0 <= value < math.inf for value in (bid, ask, bid_size, ask_size)):
        return None
    # The SDK does not guarantee exchange book timestamps for A shares.
    return {"ts": received_ms, "bid": bid, "ask": ask, "bid_size": bid_size, "ask_size": ask_size,
            "time_basis": "received", "inference_eligible": False, "source": "live"}


class Pipe:
    def __init__(self, target):
        self.target = target
        self.lock = threading.Lock()

    def send(self, kind, **fields):
        record = json.dumps({"event": kind, **fields}, ensure_ascii=True, allow_nan=False)
        with self.lock:
            self.target.write(record + "\n")
            self.target.flush()

    def trades(self, data, symbol, source):
        rows = [trade for row in data.itertuples(index=False)
                if (trade := trade_row(row, symbol, source)) is not None]
        rows.sort(key=lambda row: (row["ts"], row["sub_ms"], int(row["trade_id"] or 0)))
        for start in range(0, len(rows), 64):
            self.send("trades", data=rows[start:start + 64])
        return rows


def run(port, code, pipe, quotes_only=False):
    try:
        import futu
    except ImportError:
        pipe.send("error", message="缺少富途 Python SDK，请在当前 Python 环境安装 futu-api", retry=False)
        return 2

    try:
        with socket.create_connection(("127.0.0.1", port), timeout=3):
            pass
    except OSError:
        pipe.send("error", message=f"本机 OpenD 未响应（端口 {port}），请启动并登录富途 OpenD", retry=True)
        return 2

    class Ticker(futu.TickerHandlerBase):
        def on_recv_rsp(self, response):
            result, rows = super().on_recv_rsp(response)
            if result == futu.RET_OK:
                pipe.trades(rows, code, "live")
            return result, rows

    class OrderBook(futu.OrderBookHandlerBase):
        def on_recv_rsp(self, response):
            received_ms = time.time_ns() // 1_000_000
            result, data = super().on_recv_rsp(response)
            if result == futu.RET_OK:
                quote = book_row(data, code, received_ms)
                if quote is not None:
                    pipe.send("quote", data=quote)
            return result, data

    # Use OpenQuoteContext only. Account authentication stays in OpenD.
    context = futu.OpenQuoteContext(host="127.0.0.1", port=port)
    try:
        result, state = context.get_global_state()
        if result != futu.RET_OK or not state.get("qot_logined"):
            pipe.send("error", message="OpenD 行情服务器未登录，请检查 OpenD", retry=True)
            return 2
        if not quotes_only:
            context.set_handler(Ticker())
        context.set_handler(OrderBook())
        if not quotes_only:
            result, reason = context.subscribe(
                [code], [futu.SubType.TICKER], is_first_push=False, subscribe_push=True
            )
            if result != futu.RET_OK:
                pipe.send("error", message=f"逐笔订阅被拒绝，请检查标的及 A 股行情权限（{reason}）", retry=False)
                return 2
        book_result, _ = context.subscribe(
            [code], [futu.SubType.ORDER_BOOK], is_first_push=quotes_only, subscribe_push=True
        )
        if quotes_only and book_result != futu.RET_OK:
            pipe.send("error", message="OpenD 盘口订阅被拒绝，请检查 A 股行情权限", retry=False)
            return 2
        pipe.send("ready", book=book_result == futu.RET_OK)
        if not quotes_only:
            result, records = context.get_rt_ticker(code, num=HISTORY_LIMIT)
            if result == futu.RET_OK:
                history = pipe.trades(records, code, "history")
                pipe.send("history", ok=True, count=len(history), oldest_ms=history[0]["ts"] if history else 0,
                          newest_ms=history[-1]["ts"] if history else 0, truncated=len(records) >= HISTORY_LIMIT)
            else:
                pipe.send("history", ok=False, count=0, error=str(records))

        while True:
            time.sleep(8.0)
            result, state = context.get_global_state()
            if result != futu.RET_OK or not state.get("qot_logined"):
                pipe.send("error", message="OpenD 行情连接已断开", retry=True)
                return 1
            pipe.send("heartbeat")
    finally:
        context.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("code")
    parser.add_argument("port", type=int)
    parser.add_argument("--quotes-only", action="store_true")
    args = parser.parse_args()
    if SYMBOL.fullmatch(args.code) is None or not 1 <= args.port <= 65535:
        parser.error("invalid A-share code or loopback port")
    # SDK diagnostics stay separate from the JSON messages on stdout.
    output = sys.stdout
    sys.stdout = sys.stderr
    pipe = Pipe(output)
    try:
        return run(args.port, args.code, pipe, args.quotes_only)
    except BrokenPipeError:
        return 1
    except (OSError, RuntimeError, AttributeError, ValueError) as error:
        pipe.send("error", message=f"OpenD 行情桥异常（{error}）", retry=True)
        return 1


if __name__ == "__main__":
    sys.exit(main())
