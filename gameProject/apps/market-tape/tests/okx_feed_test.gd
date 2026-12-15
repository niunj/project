extends SceneTree

const Feed := preload("res://data/okx_feed.gd")
const BASE_MS := 1_795_000_000_000

class FixtureFeed extends Feed:
	func _request_instrument() -> void:
		_waiting_instrument = true

var _failures: Array[String] = []
var _trades: Array[Dictionary] = []
var _quotes: Array[Dictionary] = []
var _history: Array[Dictionary] = []
var _feed: Node


func _initialize() -> void:
	call_deferred("_run")


func _run() -> void:
	OS.set_environment("MARKET_TAPE_OKX_REGION", "global")
	var args := OS.get_cmdline_user_args()
	var live_symbol := "BTC-USDT" if "--live" in args else ""
	for arg: String in args:
		if arg.begins_with("--live="):
			live_symbol = arg.trim_prefix("--live=")
	_feed = FixtureFeed.new() if live_symbol.is_empty() else Feed.new()
	root.add_child(_feed)
	_feed.trade_received.connect(func(record: Dictionary) -> void: _trades.append(record))
	_feed.quote_received.connect(func(record: Dictionary) -> void: _quotes.append(record))
	_feed.history_completed.connect(func(info: Dictionary) -> void: _history.append(info))
	if not live_symbol.is_empty():
		await _live(live_symbol)
	else:
		_fixtures()
	_feed.stop()
	for failure in _failures:
		printerr(failure)
	if _failures.is_empty():
		print("OKX feed passed")
	quit(0 if _failures.is_empty() else 1)


func _fixtures() -> void:
	_feed.start("BTC-USD-SWAP")
	_expect(_history.size() == 1 and not _history[0].ok, "derivative symbol did not fail")
	_history.clear()
	_feed.start(" bTc-usdT ")
	_feed.set_process(false)
	_expect(_feed.price_unit == "USDT" and _feed.quantity_unit == "BTC" and _feed.quote_size_unit == "BTC",
		"base and quote currency were not preserved")
	_expect(_feed._trades.url == "wss://ws.okx.com/ws/v5/business" and _feed._quotes.url == "wss://ws.okx.com/ws/v5/public",
		"incorrect sockets for exact fills and top of book")
	_feed._handle_message(_feed._trades, _subscribe("trades-all"), 10)
	_feed._handle_message(_feed._quotes, _subscribe("bbo-tbt"), 10)
	_expect(_feed.is_streaming, "correct trade subscription was not acknowledged")

	var order_book := {
		"ts": str(BASE_MS + 299), "bids": [["47806.000001", "0.003", "0", "1"]], "asks": [],
	}
	_feed._handle_message(_feed._quotes, _push("bbo-tbt", [order_book]), 11)
	_expect(_quotes.size() == 1 and _quotes[0].bid == 47806.000001 and _quotes[0].ask == 0.0
		and _quotes[0].bid_size == 0.003, "quote precision or emptied side was lost")
	var malformed := _trade_row(301)
	malformed["side"] = "not a direction"
	_feed._handle_message(_feed._trades, _push("trades-all", [_trade_row(300), malformed]), 12)
	_expect(_trades.size() == 1 and _trades[0].source == "live" and _trades[0].side == 1,
		"valid live trade was not kept or malformed trade leaked")
	var precise := _trade_row(400)
	precise["tradeId"] = "9007199254740993011"
	_expect(_feed._trade(precise, "history").id == "OKX:BTC-USDT:9007199254740993011",
		"provider ID lost integer precision")

	_feed._pending_from = 0
	_feed._fill = Feed.Backfill.new(BASE_MS + 199, true, "300")
	var first_page: Array = []
	for id in range(300, 200, -1):
		first_page.append(_trade_row(id))
	_feed._handle_history_page(first_page, 100)
	_expect(_feed._fill.cursor == "201" and _feed._fill.due == 100 + Feed.HISTORY_PAUSE_MS,
		"history did not page by the smallest exchange trade ID")
	_expect(_trades.size() == 100 and _trades[1].trade_id == "201" and _trades.back().trade_id == "299",
		"first page was delayed or not emitted in exchange order")
	_feed._handle_history_page([_trade_row(201), _trade_row(200), _trade_row(199), _trade_row(198)], 300)
	_expect(_history.size() == 1 and _history[0].ok and not _history[0].truncated and _history[0].count == 101,
		"initial history count/coverage did not handle overlap")
	_expect(_trades.size() == 102 and _trades[100].trade_id == "199" and _trades.back().trade_id == "200"
		and _trades[100].side == -1, "older history page has wrong trade direction or order")

	_feed._disconnected(_feed._trades, 500, "test disconnect")
	_expect(not _feed.is_streaming and _feed._repair_from == BASE_MS + 300, "failed to retain reconnect boundary")
	_feed._handle_message(_feed._trades, _subscribe("trades-all"), 600)
	_feed._handle_message(_feed._trades, _push("trades-all", [_trade_row(401)]), 601)
	_expect(_feed._pending_from == BASE_MS + 300 and _feed.is_streaming, "reconnected flow did not queue gap backfill")
	_feed._fill = Feed.Backfill.new(BASE_MS + 300, false, "401")
	_feed._handle_history_page([_trade_row(400)], 602)
	_expect(_feed._fill.head_retries == 1 and _feed._fill.delivered == 0, "stale REST head falsely bridged live prints")
	_feed._fill.head_retries = 3
	_feed._handle_history_page([_trade_row(400)], 603)
	_expect(_history.size() == 2 and not _history[1].initial and _history[1].truncated,
		"history unable to overlap the socket was presented as complete")
	_feed.stop()
	_expect(not _feed.is_streaming and _feed._fill == null and _feed._trades == null,
		"stop retained live or pending state")
	_swap_fixtures()
	_option_and_xperp_fixtures()
	_connection_recovery_fixtures()


func _connection_recovery_fixtures() -> void:
	var background := Feed.new()
	root.add_child(background)
	background.set_foreground(false)
	background.start("ETH-USDT")
	background.set_process(false)
	_feed.start("BTC-USDT")
	_feed.set_process(false)
	var now := Time.get_ticks_msec()
	_expect(not Feed._take_connection_slot(background._trades, now)
		and Feed._take_connection_slot(_feed._trades, now), "background watch preceded the current market")
	_expect(not Feed._take_connection_slot(_feed._quotes, now + Feed.CONNECT_SPACING_MS - 1)
		and Feed._take_connection_slot(_feed._quotes, now + Feed.CONNECT_SPACING_MS),
		"consecutive foreground connections bypassed the shared pacing")

	var failure_at := now + Feed.CONNECT_SPACING_MS + 1
	_feed._handle_message(_feed._trades, {"event": "error", "code": "60014"}, failure_at)
	_feed._handle_message(_feed._quotes, _subscribe("bbo-tbt"), failure_at + 1)
	var health: Dictionary = _feed.connection_health()
	_expect(health.state == "retrying" and health.trade.code == "60014" and not _feed._trades.disabled,
		"the rate limit disabled retries or was hidden by the quote subscription")
	var resume_at := failure_at + Feed.RATE_LIMIT_WAIT_MS
	_expect(not Feed._take_connection_slot(background._trades, resume_at - 1)
		and Feed._take_connection_slot(_feed._trades, resume_at), "the OKX limit did not cool down before reconnecting")

	var records_before := _trades.size()
	var data := _push("trades-all", [_trade_row(502)])
	_feed._handle_message(_feed._trades, data, resume_at)
	_expect(not _feed.is_streaming and _trades.size() == records_before,
		"unsolicited data established the stream")
	_feed._trades.sent = true
	_feed._handle_message(_feed._trades, data, resume_at + 1)
	_expect(_feed.is_streaming and _feed.connection_health().trade.has_data and _trades.size() == records_before + 1,
		"valid data from the requested subscription did not establish the stream before the acknowledgement")
	background.stop()


func _swap_fixtures() -> void:
	_feed.start("ANTHROPIC-USDT-SWAP")
	_feed.set_process(false)
	var instrument := {"instId": _feed._symbol, "instType": "SWAP", "state": "live", "ctType": "linear",
		"settleCcy": "USDT", "ctValCcy": "ANTHROPIC", "ctVal": "0.1", "preMktSwTime": str(BASE_MS)}
	_expect(_feed._apply_instrument({"code": "0", "data": [instrument]}), "live linear instrument metadata was rejected")
	_expect(_feed._history_floor_ms == BASE_MS, "contract switch boundary was lost")
	var row := _trade_row(300)
	row.instId = _feed._symbol
	row.px = "123.45"
	row.sz = "3"
	var trade: Dictionary = _feed._trade(row, "history")
	_expect(trade.get("id") == "OKX:ANTHROPIC-USDT-SWAP:300" and trade.get("contracts") == 3.0
		and is_equal_approx(float(trade.get("size", 0.0)), 0.3), "swap fills did not preserve IDs and convert sizes")
	var quote: Dictionary = _feed._quote({"ts": str(BASE_MS + 300), "bids": [["123.44", "5"]], "asks": [["123.45", "6"]]})
	_expect(quote.get("bid_contracts") == 5.0 and quote.get("ask_contracts") == 6.0
		and is_equal_approx(float(quote.get("bid_size", 0.0)), 0.5)
		and is_equal_approx(float(quote.get("ask_size", 0.0)), 0.6), "swap book did not preserve and convert amounts")
	instrument.ctType = "inverse"
	_expect(not _feed._apply_instrument({"code": "0", "data": [instrument]}), "unsupported contract metadata was accepted")


func _option_and_xperp_fixtures() -> void:
	const OPTION := "BTC-USD-261209-52000-C"
	const LINEAR_OPTION := "SOL-USD_UM-261209-50.5-P"
	const XPERP := "AAPL-USD_UM_XPERP-310613"
	_expect(Feed.instrument_type(" us100-usdt-swap ") == "SWAP" and Feed.instrument_type(XPERP) == "FUTURES"
		and Feed.instrument_type(LINEAR_OPTION) == "OPTION" and Feed.instrument_type("BTC-USD-261209-0-C").is_empty(),
		"live stock perpetual, dated future or option IDs were classified incorrectly")
	_expect(Feed.quotation_unit(OPTION) == "BTC" and Feed.quotation_unit(LINEAR_OPTION) == "USD" and Feed.quotation_unit(XPERP) == "USD",
		"coin premium, USD premium or X-Perp price units were confused with settlement symbols")
	_feed.start(OPTION)
	_feed.set_process(false)
	_expect(_feed._instrument_path().contains("instType=OPTION") and _feed._instrument_path().contains("instFamily=BTC-USD"),
		"option metadata request did not include its required family")
	var option_channel := {"channel": "option-trades", "instType": "OPTION", "instId": OPTION}
	_expect(_feed._trades.url == "wss://ws.okx.com/ws/v5/public"
		and _feed._subscription_arg(_feed._trades) == option_channel,
		"option trades did not subscribe to the exact public contract")
	var instrument := {"instId": OPTION, "instType": "OPTION", "state": "live", "ctType": "inverse",
		"settleCcy": "BTC", "ctValCcy": "BTC", "ctVal": "1", "ctMult": "0.01"}
	_expect(_feed._apply_instrument({"code": "0", "data": [instrument]}), "coin option metadata was rejected")
	var incomplete := instrument.duplicate()
	incomplete.erase("ctMult")
	_expect(not _feed._apply_instrument({"code": "0", "data": [incomplete]}), "a missing option multiplier was assumed to be one")
	_feed._handle_message(_feed._trades, {"event": "subscribe", "arg": option_channel}, 100)
	var row := {"instId": OPTION, "tradeId": "201", "ts": str(BASE_MS), "px": "0.0005", "side": "sell", "sz": "99"}
	var history: Dictionary = _feed._trade(row, "history")
	var sample: Dictionary = _feed._trade(row, "rest_poll")
	_expect(history.get("source") == "history" and sample.get("source") == "rest_poll"
		and is_equal_approx(float(history.get("size", 0.0)), 0.99) and history.get("contracts") == 99.0,
		"option history or polling was marked live, or premium quantity ignored the multiplier")
	var before := _trades.size()
	_feed._handle_message(_feed._trades, {"arg": option_channel, "data": [row]}, 101)
	_expect(_trades.size() == before and not _feed.connection_health().trade.has_data,
		"the potentially cached first option trade activated live status")
	var family_channel := {"channel": "option-trades", "instType": "OPTION", "instFamily": "BTC-USD"}
	var other_contract := row.duplicate()
	other_contract.instId = "BTC-USD-261209-52000-P"
	_feed._handle_message(_feed._trades, {"arg": family_channel, "data": [other_contract]}, 102)
	_expect(_trades.size() == before, "another option contract leaked into the selected tape")
	row.tradeId = "202"
	row.ts = str(BASE_MS + 1)
	_feed._handle_message(_feed._trades, {"arg": family_channel, "data": [row]}, 103)
	_expect(_trades.size() == before + 1 and _trades.back().source == "live" and _feed.connection_health().trade.has_data,
		"fresh option WebSocket response did not establish live data")
	_feed._disconnected(_feed._trades, 104, "fixture disconnect")
	_feed._handle_message(_feed._trades, {"event": "subscribe", "arg": option_channel}, 105)
	_feed._handle_message(_feed._trades, {"arg": option_channel, "data": [row]}, 106)
	_expect(_trades.size() == before + 1 and not _feed.connection_health().trade.has_data,
		"first option update after reconnect reactivated live status from cached data")
	var book: Dictionary = _feed._quote({"ts": str(BASE_MS), "bids": [["0.0004", "723"]], "asks": [["0.0006", "912"]]})
	_expect(is_equal_approx(float(book.get("bid_size", 0.0)), 7.23) and book.get("ask_contracts") == 912.0,
		"option book sizes did not preserve raw contracts and normalize to underlying units")

	_feed.start(XPERP)
	_feed.set_process(false)
	instrument = {"instId": XPERP, "instType": "FUTURES", "state": "live", "ctType": "linear",
		"settleCcy": "USD", "ctValCcy": "AAPL", "ctVal": "1", "ctMult": "1"}
	_expect(_feed._instrument_path().contains("instType=FUTURES") and _feed._trades.channel == "trades-all"
		and _feed._apply_instrument({"code": "0", "data": [instrument]}), "stock X-Perp used the wrong market feed or specification")
	row = {"instId": XPERP, "tradeId": "193543", "ts": str(BASE_MS), "px": "348.4", "side": "sell", "sz": "0.4"}
	var stock: Dictionary = _feed._trade(row, "history")
	_expect(stock.get("contracts") == 0.4 and stock.get("size") == 0.4 and _feed.price_unit == "USD",
		"stock X-Perp lost fractional contracts or quotation currency")
	_feed.stop()


func _live(symbol: String) -> void:
	var instrument_type := Feed.instrument_type(symbol)
	var history_minutes := "180" if instrument_type in ["FUTURES", "OPTION"] else "1"
	OS.set_environment("MARKET_TAPE_OKX_HISTORY_MINUTES", history_minutes)
	_feed.status_changed.connect(func(message: String) -> void: print(message))
	_feed.start(symbol)
	var until := Time.get_ticks_msec() + 60_000
	while Time.get_ticks_msec() < until:
		if _feed.is_streaming and not _quotes.is_empty() and not _history.is_empty() and not _trades.is_empty():
			break
		await create_timer(0.1).timeout
	_expect(_feed.is_streaming, "official OKX trade WebSocket did not subscribe")
	_expect(not _quotes.is_empty(), "official OKX bbo-tbt did not send prices")
	_expect(not _history.is_empty() and _history[0].ok and _history[0].count > 0,
		"official OKX REST did not return historical trades")
	if symbol.ends_with("-SWAP"):
		_expect(_trades.any(func(trade: Dictionary) -> bool: return trade.has("contracts") and trade.source == "live"),
			"live swap trades did not preserve exchange size")
	if instrument_type in ["FUTURES", "OPTION"]:
		_expect(_trades.any(func(trade: Dictionary) -> bool: return trade.has("contracts")),
			"official derivative trade records did not preserve exchange size")
		print("Derivative sources: ", _trades.map(func(row: Dictionary) -> String: return row.source).count("live"), " WS trades")
	print(symbol, ", ", _trades.size(), " trade records, ", _quotes.size(), " quotes, ", _history.size(), " history batches")
	if _history.is_empty() and _feed._fill != null:
		print("Backfill pending, pages ", _feed._fill.pages, ", rows ", _feed._fill.delivered,
			", connection retries ", _feed._fill.retries, ", head retries ", _feed._fill.head_retries)


func _trade_row(id: int) -> Dictionary:
	return {
		"ts": str(BASE_MS + id), "instId": "BTC-USDT", "tradeId": str(id),
		"px": "47806.05", "sz": "0.00002109", "side": "buy" if id % 2 == 0 else "sell",
	}


func _push(channel: String, records: Array) -> Dictionary:
	return {"arg": {"channel": channel, "instId": "BTC-USDT"}, "data": records}


func _subscribe(channel: String) -> Dictionary:
	return {"arg": {"channel": channel, "instId": "BTC-USDT"}, "event": "subscribe"}


func _expect(condition: bool, message: String) -> void:
	if not condition:
		_failures.append(message)
