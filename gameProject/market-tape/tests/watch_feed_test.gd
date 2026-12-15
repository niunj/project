extends SceneTree

const WatchFeed := preload("res://data/watch_feed.gd")
var _failures: Array[String] = []
var _quotes: Array[Dictionary] = []
var _statuses: Array[String] = []


func _initialize() -> void:
	call_deferred("_run")


func _run() -> void:
	var payload := {"quotes": {"BRK.B": {"t": "2026-12-04T23:04:17.123456789+08:00",
		"bp": 100.5, "ap": 100.7, "bs": 6, "as": 4}}}
	var alpaca := WatchFeed._alpaca_quote(payload, "BRK.B")
	_expect(alpaca.ts == 1_796_396_657_123 and alpaca.sub_ms == 456789, "keep Alpaca fractional exchange time")
	_expect(WatchFeed._alpaca_quote(payload, "AAPL").is_empty(), "reject another stock’s quote")
	payload.quotes["BRK.B"]["bp"] = 0
	_expect(WatchFeed._alpaca_quote(payload, "BRK.B").is_empty(), "ignore incomplete quotes")
	_expect(WatchFeed._rate_limit_wait(PackedStringArray(["Retry-After: 3", "X-RateLimit-Reset: 15"]),
		10_000) == 5_250, "respect the longer supplied wait")

	var watcher := WatchFeed.new()
	root.add_child(watcher)
	watcher.quote_received.connect(_quotes.append)
	watcher.status_changed.connect(_statuses.append)
	OS.set_environment("MARKET_TAPE_OKX_REGION", "global")
	watcher.start({"provider": "okx", "symbol": " btc-usdt "})
	var adapter: Node = watcher._adapter
	adapter.set_process(false)
	_expect(adapter._trades == null and adapter._pending_from == 0,
		"quote monitoring skips the OKX trade socket and history")
	adapter._handle_message(adapter._quotes,
		{"event": "subscribe", "arg": {"channel": "bbo-tbt", "instId": "BTC-USDT"}}, 1)
	_expect(adapter.is_streaming and "买一卖一" in _statuses.back(), "report a quote-only subscription")
	var raw := {"ts": 1_796_396_657_123, "bid": 101.0, "ask": 102.0, "bid_size": 9.0, "ask_size": 2.0}
	adapter.quote_received.emit(raw)
	adapter.quote_received.emit(raw)
	var older := raw.duplicate()
	older.ts -= 1
	adapter.quote_received.emit(older)
	_expect(_quotes.size() == 1 and _quotes[0].symbol == "BTC-USDT" and _quotes[0].provider == "okx",
		"bind to the selected instrument and reject replayed quotes")
	if not _quotes.is_empty():
		_expect(_quotes[0].time_basis == "exchange" and _quotes[0].ts == raw.ts
			and _quotes[0].received_ts > 0, "keep clock provenance")
	watcher.stop()
	adapter.quote_received.emit(raw)
	_expect(_quotes.size() == 1, "ignore emissions from stopped sources")

	watcher.start({"provider": "ashare", "symbol": "not-an-A-share"})
	adapter = watcher._adapter
	var local := raw.duplicate()
	local.time_basis = "received"
	adapter.quote_received.emit(local)
	_expect(_quotes.size() == 2 and _quotes.back().time_basis == "received",
		"preserve the OpenD receipt clock as such")
	watcher.stop()
	for failure in _failures:
		printerr(failure)
	if _failures.is_empty():
		print("Watch quote feed passed")
	quit(0 if _failures.is_empty() else 1)


func _expect(condition: bool, failure: String) -> void:
	if not condition:
		_failures.append(failure)
