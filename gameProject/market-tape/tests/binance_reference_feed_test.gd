extends SceneTree

const Reference := preload("res://data/binance_reference_feed.gd")
const EXCHANGE_MS := 1_796_396_657_143
const RECEIVED_MS := EXCHANGE_MS + 74

var _failures: Array[String] = []
var _trades: Array[Dictionary] = []
var _statuses: Array[String] = []


func _initialize() -> void:
	call_deferred("_run")


func _run() -> void:
	var feed := Reference.new()
	root.add_child(feed)
	feed.trade_received.connect(_trades.append)
	feed.status_changed.connect(_statuses.append)
	_fixtures(feed)
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--live="):
			await _live(feed, arg.trim_prefix("--live="))
	feed.stop()
	for failure in _failures:
		printerr(failure)
	if _failures.is_empty():
		print("Binance reference feed passed")
	quit(0 if _failures.is_empty() else 1)


func _fixtures(feed: Node) -> void:
	for base in ["BTC", "ETH", "ETC", "SOL"]:
		var spot: Dictionary = Reference.mapping(" " + base.to_lower() + "-usdt ")
		_expect(spot.symbol == base + "USDT" and spot.market == "spot", "map " + base + " spot")
		_expect(spot.url == "wss://data-stream.binance.vision/ws/" + base.to_lower() + "usdt@trade",
			"market-data-only raw spot stream")
	var future := Reference.mapping("ANTHROPIC-USDT-SWAP")
	_expect(future.symbol == "ANTUSDT" and future.url == "wss://fstream.binance.com/market/ws/antusdt@aggTrade",
		"route the renamed Anthropic perpetual to the USD-M market stream")
	for base in ["BTC", "ETH", "ETC", "SOL", "XRP", "DOGE", "ADA", "LINK"]:
		var perpetual := Reference.mapping(base + "-USDT-SWAP")
		_expect(perpetual.symbol == base + "USDT" and perpetual.market == "usdm",
			"match " + base + " USDT perpetual explicitly")
		_expect(perpetual.url == "wss://fstream.binance.com/market/ws/" + base.to_lower() + "usdt@aggTrade",
			"use the public aggregate futures channel for " + base)
	for symbol in ["ANT-USDT", "ANTHROPIC-USDT", "OKB-USDT", "PEPE-USDT-SWAP", "1000SHIB-USDT-SWAP",
			"BTC-USDC-SWAP", "ETH-USDC"]:
		_expect(Reference.mapping(symbol).is_empty(), "reject unverified mapping " + symbol)
	feed.start({"provider": "alpaca", "symbol": "BTC-USDT"})
	_expect(not feed._active and not _statuses.is_empty(), "reject an unrelated provider")
	feed.start({"provider": "okx", "symbol": "BTC-USDT"})
	feed.set_process(false)

	var first := _spot("9007199254740993", "BTCUSDT", EXCHANGE_MS, "false")
	feed._on_packet(first, RECEIVED_MS, 100)
	_expect(_trades.size() == 1 and feed.is_streaming, "emit canonical spot trade")
	if not _trades.is_empty():
		var row := _trades[0]
		_expect(row.id == "BINANCE:spot:BTCUSDT:9007199254740993" and row.trade_id == "9007199254740993",
			"preserve the public trade ID beyond double integer precision")
		_expect(row.ts == EXCHANGE_MS and row.received_ts == RECEIVED_MS and row.side == 1
			and row.price == 60321.2 and row.size == 0.025 and row.source == "live",
			"retain separate clocks, positive size, and taker-buy side")

	feed._on_packet(first, RECEIVED_MS, 101)
	feed._on_packet(_spot("9007199254740992", "BTCUSDT", EXCHANGE_MS, "false"), RECEIVED_MS, 102)
	feed._on_packet(_spot("9007199254740994", "ETHUSDT", EXCHANGE_MS, "false"), RECEIVED_MS, 103)
	feed._on_packet(_spot("9007199254740994", "BTCUSDT", EXCHANGE_MS + 20_000, "false"), RECEIVED_MS, 104)
	feed._on_packet(_spot("9007199254740994", "BTCUSDT", EXCHANGE_MS - 125_000, "false"), RECEIVED_MS, 105)
	feed._on_packet(_spot("9007199254740994", "BTCUSDT", EXCHANGE_MS, "1"), RECEIVED_MS, 106)
	_expect(_trades.size() == 1, "reject duplicate, mismatched, stale, future, and malformed rows")

	feed._retry("模拟断开", 200)
	_expect(not feed.is_streaming and feed._next_attempt == 1200 and feed._retry_ms == 2000,
		"retry after interruption with bounded backoff")
	feed._on_packet(first, RECEIVED_MS, 201)
	_expect(_trades.size() == 1, "preserve deduplication over reconnect")
	feed._on_packet(_spot("9007199254740994", "BTCUSDT", EXCHANGE_MS, "true"), RECEIVED_MS, 202)
	_expect(_trades.size() == 2 and _trades.back().side == -1 and feed._retry_ms == 1000,
		"buyer maker is taker sell, and new data resets backoff")
	feed.stop()
	feed._on_packet(_spot("9007199254740995", "BTCUSDT", EXCHANGE_MS, "false"), RECEIVED_MS, 203)
	_expect(_trades.size() == 2 and not feed.is_streaming, "stop drops obsolete messages")

	feed.start({"provider": "okx", "symbol": "ANTHROPIC-USDT-SWAP"})
	feed.set_process(false)
	var packet := '{"e":"aggTrade","s":"ANTUSDT","a":72,"p":"156.03","q":"0.120","m":false,"T":%d}' % EXCHANGE_MS
	feed._on_packet(packet.replace("ANTUSDT", "ANTHROPICUSDT"), RECEIVED_MS, 205)
	feed._on_packet(packet, RECEIVED_MS, 206)
	_expect(_trades.size() == 3 and _trades.back().id == "BINANCE:usdm:ANTUSDT:72"
		and _trades.back().okx_symbol == "ANTHROPIC-USDT-SWAP", "map only the expected aggregate execution")
	feed._on_packet('{"e":"serverShutdown"}', RECEIVED_MS, 207)
	_expect(not feed.is_streaming and feed._next_attempt == 1207, "respect an upstream shutdown notification")
	feed.stop()

	feed.start({"provider": "okx", "symbol": "BTC-USDT-SWAP"})
	feed.set_process(false)
	feed._on_packet(first, RECEIVED_MS, 301)
	feed._on_packet(packet.replace("ANTUSDT", "BTCUSDT"), RECEIVED_MS, 302)
	_expect(_trades.size() == 4 and _trades.back().id == "BINANCE:usdm:BTCUSDT:72"
		and _trades.back().okx_symbol == "BTC-USDT-SWAP", "keep BTC spot and perpetual execution feeds distinct")
	feed.stop()


func _spot(trade_id: String, symbol: String, timestamp: int, maker: String) -> String:
	return '{"e":"trade","s":"%s","t":%s,"p":"60321.2","q":"0.025","m":%s,"T":%d}' % [
		symbol, trade_id, maker, timestamp]


func _live(feed: Node, symbol: String) -> void:
	var previous := _trades.size()
	feed.start({"provider": "okx", "symbol": symbol})
	var deadline := Time.get_ticks_msec() + 15_000
	while _trades.size() == previous and Time.get_ticks_msec() < deadline:
		await create_timer(0.1).timeout
	feed.stop()
	_expect(_trades.size() > previous, "no public live execution for %s (%s)" % [symbol, _statuses.back()])
	if _trades.size() > previous:
		var row: Dictionary = _trades.back()
		print("Public %s %s trade received with local delay %d ms." % [
			row.market, row.symbol, row.received_ts - row.ts])


func _expect(condition: bool, failure: String) -> void:
	if not condition:
		_failures.append(failure)
