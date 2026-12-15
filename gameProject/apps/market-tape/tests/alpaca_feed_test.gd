extends SceneTree

const AlpacaFeed := preload("res://data/feed.gd")

var _failures := 0


class StubFeed extends AlpacaFeed:
	var requested_pages: Array[String] = []

	func _request_history_page() -> void:
		_history_request_at = 0
		requested_pages.append(_history_page)


func _initialize() -> void:
	_test_stream_and_reconciliation()
	if _failures == 0:
		print("Alpaca feed passed: wire precision, quote updates, amendments, pagination and reconnect")
	quit(_failures)


func _test_stream_and_reconciliation() -> void:
	var feed := StubFeed.new()
	var trades: Array[Dictionary] = []
	var removed: Array[String] = []
	var quotes: Array[Dictionary] = []
	var reports: Array[Dictionary] = []
	feed.trade_received.connect(func(trade: Dictionary) -> void: trades.append(trade))
	feed.trade_removed.connect(func(id: String) -> void: removed.append(id))
	feed.quote_received.connect(func(quote: Dictionary) -> void: quotes.append(quote))
	feed.history_completed.connect(func(info: Dictionary) -> void: reports.append(info))

	var stamp := feed._parse_time("2026-12-04T15:04:17.123456789Z")
	_expect(stamp.size() == 2 and stamp[0] % 1000 == 123 and stamp[1] == 456789, "preserve RFC3339 nanoseconds")
	_expect(feed._parse_time("2026-12-04T23:04:17.123456789+08:00") == stamp, "normalize offset to UTC")
	feed._active = true
	feed._symbol = "AAPL"
	feed._socket = WebSocketPeer.new()
	feed._on_socket_payload(feed._parse_json('[{"T":"subscription","trades":["AAPL"],"quotes":["AAPL"]}]'))
	_expect(feed.is_streaming and feed._pending_end_ms > 0, "subscription schedules initial backfill")
	feed._begin_history()
	_expect(feed.requested_pages == [""], "start backfill from first page")

	feed._on_socket_payload(feed._parse_json('''[
		{"T":"t","S":"AAPL","x":"V","i":18446744073709551613,"p":140.18,"s":25,"t":"2026-12-04T15:04:17.123456789Z"},
		{"T":"t","S":"AAPL","x":"V","i":18446744073709551614,"p":140.23,"s":50,"t":"2026-12-04T15:04:17.123456788Z"},
		{"T":"q","S":"AAPL","bp":140.18,"ap":140.24,"bs":1,"as":3,"t":"2026-12-04T15:04:17.123456789Z"},
		{"T":"q","S":"AAPL","bp":0,"ap":140.24,"bs":0,"as":3,"t":"2026-12-04T15:04:18.123456789Z"},
		{"T":"x","S":"AAPL","x":"V","i":18446744073709551613,"a":"C","t":"2026-12-04T15:04:25.220Z"},
		{"T":"c","S":"AAPL","x":"V","oi":18446744073709551614,"ci":18446744073709551615,"cp":140.22,"cs":40,"t":"2026-12-04T15:04:27.220Z"}
	]'''))
	_expect(trades.size() == 3 and removed.size() == 2, "cancel and replace stream prints")
	if trades.size() == 3 and removed.size() == 2:
		_expect(trades[0].id.ends_with("18446744073709551613"), "preserve full exchange trade ID")
		_expect(trades[1].id.ends_with("18446744073709551614"), "keep adjacent large IDs distinct")
		_expect(trades[2].id.ends_with("18446744073709551615"), "preserve corrected trade ID")
		_expect(removed == [trades[0].id, trades[1].id], "amend the exact original trade IDs")
		_expect(trades[2].ts == stamp[0] and trades[2].sub_ms == 456788, "place correction at original time")
	_expect(quotes.size() == 2 and quotes[0].ask_size == 3 and quotes[1].bid == 0, "carry round lots and empty quote side")

	feed._on_history_response(HTTPRequest.RESULT_SUCCESS, 429, PackedStringArray(), PackedByteArray())
	_expect(feed._history_retries == 1 and feed._history_request_at > Time.get_ticks_msec(), "schedule retry after rate limit")
	feed._on_history_response(HTTPRequest.RESULT_SUCCESS, 200, PackedStringArray(), '''{
		"next_page_token":"./token==", "trades":[
			{"x":"V","i":18446744073709551613,"p":140.18,"s":25,"t":"2026-12-04T15:04:17.123456789Z"},
			{"x":"V","i":31,"p":140.11,"s":75,"t":"2026-12-04T15:04:17.123456788Z"}
		]
	}'''.to_utf8_buffer())
	feed._request_history_page()
	_expect(feed.requested_pages == ["", "./token=="], "retain opaque pagination token verbatim")
	feed._on_history_response(HTTPRequest.RESULT_SUCCESS, 200, PackedStringArray(), '''{
		"next_page_token":null, "trades":[
			{"x":"V","i":23,"p":140.04,"s":75,"t":"2026-12-04T15:04:10.123456788Z"},
			{"x":"V","i":22,"p":140.04,"s":75,"t":"2026-12-04T15:04:09.123456788Z","u":"incorrect"}
		]
	}'''.to_utf8_buffer())
	feed._drain_history()
	_expect(reports.size() == 1 and reports[0].ok and reports[0].count == 2, "report only valid backfill records")
	_expect(trades.size() == 5 and trades[3].ts < trades[4].ts, "deliver oldest first without resurrecting cancels")
	_expect(removed.size() == 3 and removed[2].ends_with(":22"), "invalidate incorrect historical print")

	feed._last_stream_ms = feed._now_ms() - 10_000
	var gap_start: int = feed._last_stream_ms - AlpacaFeed.OVERLAP_MS
	feed._connection_lost("fixture disconnect")
	_expect(not feed.is_streaming and feed._connect_at > Time.get_ticks_msec(), "retry a dropped subscription")
	feed._on_subscription()
	_expect(feed.is_streaming and feed._pending_start_ms == gap_start, "fill reconnect gap with overlap")
	feed.stop()
	feed.free()


func _expect(condition: bool, description: String) -> void:
	if not condition:
		_failures += 1
		printerr("FAIL: ", description)
