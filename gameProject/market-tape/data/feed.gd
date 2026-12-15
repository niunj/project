extends Node

signal trade_received(trade: Dictionary)
signal trade_removed(id: String)
signal quote_received(quote: Dictionary)
signal status_changed(message: String)
signal history_completed(info: Dictionary)

const STREAM_URL := "wss://stream.data.alpaca.markets/v2/"
const HISTORY_URL := "https://data.alpaca.markets/v2/stocks/%s/trades"
const DAY_MS := 86_400_000
const OVERLAP_MS := 5_000
const PAGE_SIZE := 2_000
const MAX_HISTORY_RECORDS := 40_000
const HISTORY_EMIT_BUDGET := 700
const MAX_SOCKET_PACKETS_PER_FRAME := 128
const CONTEXT_GENERATION_SIZE := 80_000
const SUBSCRIBE_TIMEOUT_MS := 15_000

var is_streaming := false
var feed_name := "IEX"

var _socket: WebSocketPeer
var _http: HTTPRequest
var _credentials := PackedStringArray()
var _symbol := ""
var _active := false
var _socket_failed_permanently := false
var _last_message := ""
var _connect_at := 0
var _subscribe_deadline := 0
var _retry_ms := 1_000
var _last_stream_ms := 0
var _recover_from_ms := 0

var _initial_end_ms := 0
var _history_days := 7
var _pending_start_ms := 0
var _pending_end_ms := 0
var _history_start_ms := 0
var _history_end_ms := 0
var _history_is_initial := false
var _history_page := ""
var _history_request_at := 0
var _history_retries := 0
var _history_rows: Array[Dictionary] = []
var _history_truncated := false
var _history_error := ""
var _history_draining := false
var _history_count := 0
var _history_oldest_ms := 0

var _cancelled := {}
var _trade_context := {}
var _older_trade_context := {}
var _wire_ids := RegEx.create_from_string('("(?:i|oi|ci)"\\s*:\\s*)([0-9]+)(\\s*[,}])')
static var _rfc3339 := RegEx.create_from_string(
	"^(\\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2})(?:\\.(\\d{1,9}))?(Z|[+-]\\d{2}:\\d{2})$"
)


func start(symbol: String) -> void:
	stop()
	_symbol = symbol.strip_edges().to_upper()
	var feed := OS.get_environment("MARKET_TAPE_ALPACA_FEED").strip_edges().to_lower()
	feed_name = "IEX" if feed.is_empty() else feed.to_upper()
	var days := OS.get_environment("MARKET_TAPE_HISTORY_DAYS").strip_edges()
	_history_days = clampi(days.to_int(), 1, 90) if days.is_valid_int() else 7
	if _symbol.is_empty() or feed_name not in ["IEX", "SIP"]:
		_start_failed("请输入股票代码，Alpaca 数据源可选 IEX 或 SIP")
		return
	_credentials = PackedStringArray([
		OS.get_environment("APCA_API_KEY_ID"), OS.get_environment("APCA_API_SECRET_KEY")
	])
	if _credentials[0].is_empty() or _credentials[1].is_empty():
		_credentials.clear()
		_start_failed("Alpaca 未连接 · 缺少 API 凭据")
		return
	if _http == null:
		_http = HTTPRequest.new()
		_http.timeout = 20.0
		_http.use_threads = true
		_http.max_redirects = 0
		_http.body_size_limit = 8 * 1024 * 1024
		add_child(_http)
		_http.request_completed.connect(_on_history_response)
	_active = true
	_connect_at = Time.get_ticks_msec()
	set_process(true)
	_connect_socket()


func stop() -> void:
	_active = false
	is_streaming = false
	set_process(false)
	_close_socket()
	if is_instance_valid(_http):
		_http.cancel_request()
	_credentials.clear()
	_socket_failed_permanently = false
	_last_message = ""
	_retry_ms = 1_000
	_last_stream_ms = 0
	_recover_from_ms = 0
	_initial_end_ms = 0
	_pending_start_ms = 0
	_pending_end_ms = 0
	_history_rows.clear()
	_history_start_ms = 0
	_history_end_ms = 0
	_history_request_at = 0
	_history_draining = false
	_cancelled.clear()
	_trade_context.clear()
	_older_trade_context.clear()


func _exit_tree() -> void:
	stop()


func _process(_delta: float) -> void:
	if not _active:
		return
	_poll_socket()
	if _history_draining:
		_drain_history()
	if _history_end_ms == 0 and _pending_end_ms > 0:
		_begin_history()
	if _history_request_at > 0 and Time.get_ticks_msec() >= _history_request_at:
		_request_history_page()


func _connect_socket() -> void:
	_status("Alpaca %s · 正在连接" % feed_name)
	_socket = WebSocketPeer.new()
	_socket.inbound_buffer_size = 4 * 1024 * 1024
	_socket.max_queued_packets = 2048
	var result := _socket.connect_to_url(STREAM_URL + feed_name.to_lower())
	if result != OK:
		_connection_lost("无法建立连接")
	else:
		_subscribe_deadline = Time.get_ticks_msec() + SUBSCRIBE_TIMEOUT_MS


func _close_socket() -> void:
	if _socket != null:
		_socket.close()
		_socket = null


func _poll_socket() -> void:
	var now := Time.get_ticks_msec()
	if _socket == null:
		if not _socket_failed_permanently and now >= _connect_at:
			_connect_socket()
		return
	_socket.poll()
	match _socket.get_ready_state():
		WebSocketPeer.STATE_OPEN:
			var packets := mini(_socket.get_available_packet_count(), MAX_SOCKET_PACKETS_PER_FRAME)
			for _packet_index in range(packets):
				var packet := _socket.get_packet().get_string_from_utf8()
				_on_socket_payload(_parse_json(packet))
				if _socket == null:
					return
		WebSocketPeer.STATE_CLOSED:
			_connection_lost("连接已断开")
			return
	if not is_streaming and now >= _subscribe_deadline:
		_connection_lost("订阅响应超时")


func _on_socket_payload(payload: Variant) -> void:
	if not payload is Array:
		return
	for message in payload:
		if not message is Dictionary:
			continue
		match message.get("T", ""):
			"success":
				_on_socket_success(message.get("msg", ""))
			"error":
				_on_socket_error(int(message.get("code", 0)))
				return
			"subscription":
				if _symbol in message.get("trades", []) and _symbol in message.get("quotes", []):
					_on_subscription()
			"t", "q", "x", "c":
				if is_streaming and message.get("S", "") == _symbol:
					_on_stream_record(message)
		if _socket == null:
			return


func _on_socket_success(message: String) -> void:
	if message == "connected":
		_send({"action": "auth", "key": _credentials[0], "secret": _credentials[1]})
	elif message == "authenticated":
		_send({"action": "subscribe", "trades": [_symbol], "quotes": [_symbol]})


func _send(message: Dictionary) -> void:
	if _socket.send_text(JSON.stringify(message)) != OK:
		_connection_lost("订阅消息发送失败")


func _on_subscription() -> void:
	if is_streaming:
		return
	var now := _now_ms()
	is_streaming = true
	_retry_ms = 1_000
	if _initial_end_ms == 0:
		_schedule_initial(now)
	else:
		var resume_from := _recover_from_ms if _recover_from_ms > 0 else _initial_end_ms
		_queue_history(maxi(1, resume_from - OVERLAP_MS), now)
	_last_stream_ms = now
	_recover_from_ms = 0
	_status("Alpaca %s · 成交 / 报价已订阅" % feed_name)


func _on_socket_error(code: int) -> void:
	match code:
		400, 401, 402, 403, 404, 405, 409, 410:
			_socket_failed_permanently = true
			_connection_lost("认证或订阅被拒绝（%d）" % code)
		406:
			_connection_lost("已达连接数上限（406）")
		_:
			_connection_lost("数据连接错误（%d）" % code)


func _connection_lost(reason: String) -> void:
	if is_streaming:
		_recover_from_ms = _last_stream_ms
	is_streaming = false
	_close_socket()
	_schedule_initial(_now_ms())
	if _socket_failed_permanently:
		_status("Alpaca %s · %s" % [feed_name, reason])
		return
	_connect_at = Time.get_ticks_msec() + _retry_ms
	_retry_ms = mini(30_000, _retry_ms * 2)
	_status("Alpaca %s · %s，正在重连" % [feed_name, reason])


func _on_stream_record(message: Dictionary) -> void:
	var stamp := _parse_time(str(message.get("t", "")))
	if stamp.is_empty():
		return
	_last_stream_ms = maxi(_last_stream_ms, stamp[0])
	match message["T"]:
		"t":
			var trade := _trade(message, stamp, "live")
			if not trade.is_empty():
				_dispatch_trade(trade)
		"q":
			var bid := _number(message.get("bp"))
			var ask := _number(message.get("ap"))
			var bid_size := _number(message.get("bs"))
			var ask_size := _number(message.get("as"))
			if bid >= 0.0 and ask >= 0.0 and bid_size >= 0.0 and ask_size >= 0.0:
				quote_received.emit({
					"ts": stamp[0], "sub_ms": stamp[1], "bid": bid, "ask": ask,
					"bid_size": int(bid_size), "ask_size": int(ask_size), "source": "live"
				})
		"x", "c":
			_apply_amendment(message, stamp)


func _apply_amendment(message: Dictionary, stamp: PackedInt64Array) -> void:
	var correcting: bool = message["T"] == "c"
	var id_field := "oi" if correcting else "i"
	var venue_id := _venue_id(message, id_field)
	if venue_id.is_empty():
		return
	var original_id := _stable_id(venue_id, stamp[0])
	var original_stamp := _find_trade_stamp(original_id)
	if original_stamp.is_empty():
		var previous_session_id := _stable_id(venue_id, stamp[0] - DAY_MS)
		var previous_stamp := _find_trade_stamp(previous_session_id)
		if not previous_stamp.is_empty() and stamp[0] - previous_stamp[0] < DAY_MS:
			original_stamp = previous_stamp
			original_id = previous_session_id
	if original_stamp.is_empty():
		original_stamp = stamp
	_cancel_trade(original_id)
	if not correcting:
		return
	var correction := {"i": message.get("ci"), "x": message.get("x"),
		"p": message.get("cp"), "s": message.get("cs")}
	var trade := _trade(correction, original_stamp, "live")
	if not trade.is_empty():
		if original_id == trade["id"]:
			_cancelled.erase(trade["id"])
		_dispatch_trade(trade)


func _cancel_trade(id: String) -> void:
	if not id.is_empty() and not _cancelled.has(id):
		_cancelled[id] = true
		trade_removed.emit(id)


func _dispatch_trade(trade: Dictionary) -> void:
	var id: String = trade["id"]
	if _cancelled.has(id):
		return
	if _trade_context.size() >= CONTEXT_GENERATION_SIZE:
		_older_trade_context = _trade_context
		_trade_context = {}
	_trade_context[id] = PackedInt64Array([trade["ts"], trade["sub_ms"]])
	trade_received.emit(trade)


func _find_trade_stamp(id: String) -> PackedInt64Array:
	if _trade_context.has(id):
		return _trade_context[id]
	return _older_trade_context.get(id, PackedInt64Array())


func _schedule_initial(end_ms: int) -> void:
	if _initial_end_ms == 0:
		_initial_end_ms = end_ms
		_queue_history(end_ms - _history_days * DAY_MS, end_ms)


func _queue_history(start_ms: int, end_ms: int) -> void:
	if start_ms >= end_ms:
		return
	_pending_start_ms = start_ms if _pending_start_ms == 0 else mini(_pending_start_ms, start_ms)
	_pending_end_ms = maxi(_pending_end_ms, end_ms)


func _begin_history() -> void:
	_history_start_ms = _pending_start_ms
	_history_end_ms = _pending_end_ms
	_pending_start_ms = 0
	_pending_end_ms = 0
	_history_is_initial = _history_start_ms <= _initial_end_ms - _history_days * DAY_MS
	_history_page = ""
	_history_retries = 0
	_history_rows.clear()
	_history_truncated = false
	_history_error = ""
	_history_count = 0
	_history_oldest_ms = 0
	_request_history_page()


func _request_history_page() -> void:
	_history_request_at = 0
	var start_time := _format_time(_history_start_ms).uri_encode()
	var end_time := _format_time(_history_end_ms).uri_encode()
	var limit := mini(PAGE_SIZE, MAX_HISTORY_RECORDS - _history_rows.size())
	var query := "?feed=%s&start=%s&end=%s&limit=%d&sort=desc&asof=-" % [
		feed_name.to_lower(), start_time, end_time, limit
	]
	if not _history_page.is_empty():
		query += "&page_token=" + _history_page.uri_encode()
	var headers := PackedStringArray([
		"Accept: application/json", "APCA-API-KEY-ID: " + _credentials[0],
		"APCA-API-SECRET-KEY: " + _credentials[1]
	])
	var result := _http.request((HISTORY_URL % _symbol.uri_encode()) + query, headers)
	if result != OK:
		_retry_history("无法发送历史请求")


func _on_history_response(result: int, code: int, headers: PackedStringArray, body: PackedByteArray) -> void:
	if not _active or _history_end_ms == 0:
		return
	if result != HTTPRequest.RESULT_SUCCESS:
		_retry_history("历史数据连接异常（%d）" % result)
		return
	if code == 429 or code >= 500:
		_retry_history("历史数据服务返回 HTTP %d" % code, _rate_limit_wait(headers) if code == 429 else 0)
		return
	if code != 200:
		_history_error = "历史数据服务返回 HTTP %d" % code
		_history_draining = true
		return
	var payload: Variant = _parse_json(body.get_string_from_utf8())
	if not payload is Dictionary or not payload.has("trades"):
		_history_error = "历史成交响应格式异常"
		_history_draining = true
		return
	var rows: Variant = payload["trades"]
	if rows == null:
		rows = []
	if not rows is Array:
		_history_error = "历史成交响应格式异常"
		_history_draining = true
		return
	_history_retries = 0
	for row in rows:
		if row is Dictionary:
			_read_history_row(row)
	var next_page := str(payload["next_page_token"]) if payload.get("next_page_token") is String else ""
	if next_page.is_empty() or _history_rows.size() >= MAX_HISTORY_RECORDS:
		_history_truncated = not next_page.is_empty()
		_history_draining = true
	elif next_page == _history_page:
		_history_error = "历史数据分页标记重复"
		_history_draining = true
	else:
		_history_page = next_page
		_history_request_at = Time.get_ticks_msec() + 1


func _read_history_row(row: Dictionary) -> void:
	var stamp := _parse_time(str(row.get("t", "")))
	if stamp.is_empty():
		return
	var trade := _trade(row, stamp, "history")
	if trade.is_empty():
		return
	if row.get("u", "") in ["canceled", "incorrect"]:
		_cancel_trade(trade["id"])
	elif _history_rows.size() < MAX_HISTORY_RECORDS:
		_history_rows.append(trade)


func _retry_history(reason: String, wait_ms: int = 0) -> void:
	if _history_retries >= 3:
		_history_error = reason
		_history_draining = true
		return
	var delay_ms := maxi(1_000 << _history_retries, wait_ms)
	_history_request_at = Time.get_ticks_msec() + delay_ms
	_history_retries += 1


func _rate_limit_wait(headers: PackedStringArray) -> int:
	for header in headers:
		if header.to_lower().begins_with("x-ratelimit-reset:"):
			var epoch := header.get_slice(":", 1).strip_edges().to_int()
			return clampi(epoch * 1_000 - _now_ms() + 250, 0, 60_000)
	return 0


func _drain_history() -> void:
	var budget := mini(HISTORY_EMIT_BUDGET, _history_rows.size())
	for _row in range(budget):
		var trade: Dictionary = _history_rows.pop_back()
		if not _cancelled.has(trade["id"]):
			if _history_count == 0:
				_history_oldest_ms = trade["ts"]
			_history_count += 1
			_dispatch_trade(trade)
	if not _history_rows.is_empty():
		return
	var info := {
		"ok": _history_error.is_empty(), "initial": _history_is_initial,
		"truncated": _history_truncated, "count": _history_count,
		"from_ms": _history_start_ms, "through_ms": _history_end_ms,
		"oldest_ms": _history_oldest_ms, "error": _history_error
	}
	_history_start_ms = 0
	_history_end_ms = 0
	_history_draining = false
	history_completed.emit(info)


func _start_failed(message: String) -> void:
	_status(message)
	history_completed.emit({"ok": false, "initial": true, "truncated": false, "count": 0,
		"from_ms": 0, "through_ms": 0, "oldest_ms": 0, "error": message})


func _status(message: String) -> void:
	if message != _last_message:
		_last_message = message
		status_changed.emit(message)


func _trade(row: Dictionary, stamp: PackedInt64Array, source: String) -> Dictionary:
	var venue_id := _venue_id(row, "i")
	var price := _number(row.get("p"))
	var amount := _number(row.get("s"))
	if venue_id.is_empty() or not is_finite(price) or price <= 0.0 or amount < 1.0:
		return {}
	return {"id": _stable_id(venue_id, stamp[0]), "ts": stamp[0], "sub_ms": stamp[1],
		"price": price, "size": int(amount), "side": 0, "source": source}


func _venue_id(row: Dictionary, field: String) -> String:
	var id: Variant = row.get(field)
	if not id is String or id.is_empty():
		return ""
	return str(row.get("x", "")) + ":" + id


func _stable_id(venue_id: String, ts_ms: int) -> String:
	# US stock sessions finish before 04:00 UTC, including during daylight saving time.
	# Group exchange IDs by their US session day even when post-market trades cross UTC midnight.
	var session_day := floori(float(ts_ms - 14_400_000) / DAY_MS)
	return "%d:%s" % [session_day, venue_id]


func _parse_json(payload: String) -> Variant:
	# Godot JSON numbers use doubles. Quote exchange IDs before parsing to preserve all uint64 digits.
	return JSON.parse_string(_wire_ids.sub(payload, '$1"$2"$3', true))


func _parse_time(value: String) -> PackedInt64Array:
	return parse_market_time(value)


static func parse_market_time(value: String) -> PackedInt64Array:
	var parts := _rfc3339.search(value)
	if parts == null:
		return PackedInt64Array()
	var seconds := Time.get_unix_time_from_datetime_string(parts.get_string(1))
	var zone := parts.get_string(3)
	if zone != "Z":
		var offset := zone.substr(1, 2).to_int() * 3600 + zone.right(2).to_int() * 60
		seconds += -offset if zone.begins_with("+") else offset
	var fraction_ns := parts.get_string(2).rpad(9, "0").to_int()
	return PackedInt64Array([seconds * 1000 + floori(float(fraction_ns) / 1_000_000), fraction_ns % 1_000_000])


func _format_time(ts_ms: int) -> String:
	return "%s.%03dZ" % [Time.get_datetime_string_from_unix_time(floori(float(ts_ms) / 1000)), ts_ms % 1000]


func _now_ms() -> int:
	return int(Time.get_unix_time_from_system() * 1000.0)


func _number(value: Variant) -> float:
	if (value is float or value is int) and is_finite(float(value)):
		return float(value)
	return -1.0
