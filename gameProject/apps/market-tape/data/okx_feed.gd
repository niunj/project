extends Node

signal trade_received(trade: Dictionary)
signal quote_received(quote: Dictionary)
signal status_changed(message: String)
signal connection_health_changed(health: Dictionary)
signal history_completed(info: Dictionary)
signal market_gap

const DOMAINS := {
	"global": ["https://openapi.okx.com", "wss://ws.okx.com"],
	"us": ["https://us.okx.com", "wss://wsus.okx.com"],
	"eea": ["https://eea.okx.com", "wss://wseea.okx.com"],
}
const TRADE_CHANNEL := "trades-all"
const OPTION_TRADE_CHANNEL := "option-trades"
const QUOTE_CHANNEL := "bbo-tbt"
const RECENT_PAGE_SIZE := 500
const HISTORY_PAGE_SIZE := 100
const MAX_HISTORY_PAGES := 76
const HISTORY_PAUSE_MS := 170
const MAX_PACKETS_PER_FRAME := 384
const INITIAL_REST_WAIT_MS := 4_000
const SUBSCRIBE_TIMEOUT_MS := 15_000
# Keep four consecutive connection attempts outside any one-second window.
const CONNECT_SPACING_MS := 425
const MAX_RETRY_MS := 30_000
const RATE_LIMIT_WAIT_MS := 5_000
const PING_IDLE_MS := 18_000
const PONG_TIMEOUT_MS := 8_000
const MAX_TIME_MS := 253_402_300_799_999

class Subscription:
	var channel: String
	var url: String
	var socket: WebSocketPeer
	var next_attempt := 0
	var retry_ms := 1_000
	var deadline := 0
	var last_packet := 0
	var pong_deadline := 0
	var sent := false
	var ready := false
	var disabled := false
	var foreground := true
	var state := "queued"
	var code := ""
	var failure := ""
	var last_data_ts := 0
	var received_data := false
	var received_option_push := false

	func _init(channel_name: String, endpoint: String) -> void:
		channel = channel_name
		url = endpoint

	func close() -> void:
		if socket != null:
			socket.close()
			socket = null
		sent = false
		ready = false
		received_data = false
		received_option_push = false
		pong_deadline = 0

class Backfill:
	var start_ms: int
	var initial: bool
	var join_id: String
	var cursor := ""
	var pages := 0
	var delivered := 0
	var due := 0
	var retries := 0
	var head_retries := 0
	var head_ms := 0
	var oldest_ms := 0
	var confirmed_join := true

	func _init(from_ms: int, is_initial: bool, stream_id: String) -> void:
		start_ms = from_ms
		initial = is_initial
		join_id = stream_id

static var _connection_queue: Array[Subscription] = []
static var _next_connection_ms := 0
static var _spot_id := RegEx.create_from_string("^[A-Z0-9]{1,20}-[A-Z0-9]{1,20}$")
static var _swap_id := RegEx.create_from_string("^[A-Z0-9]{1,20}-(USDT|USDC|USD_UM)-SWAP$")
static var _future_id := RegEx.create_from_string("^[A-Z0-9]{1,20}-(USDT|USDC|USD_UM|USD_UM_XPERP)-[0-9]{6}$")
static var _option_id := RegEx.create_from_string("^[A-Z0-9]{1,20}-(USD|USD_UM|USDT)-[0-9]{6}-[0-9]{1,12}(\\.[0-9]{1,8})?-[CP]$")

var is_streaming := false
var feed_name := "OKX"
var price_unit := ""
var quantity_unit := ""
var quote_size_unit := ""

var _symbol := ""
var _product_type := ""
var _rest_base := ""
var _active := false
var _trades: Subscription
var _quotes: Subscription
var _http: HTTPRequest
var _last_status := ""
var _last_stream_ts := 0
var _last_history_ts := 0
var _stream_first_id := ""
var _repair_from := 0
var _pending_from := 0
var _pending_at := 0
var _initial_done := false
var _fill: Backfill
var _waiting_instrument := false
var _metadata_state := "idle"
var _metadata_code := ""
var _metadata_failure := ""
var _metadata_next_ms := 0
var _metadata_retry_ms := 1_000
var _start_error_code := ""
var _start_error := ""
var _history_status := ""
var _contract_value := 1.0
var _history_floor_ms := 0
var _quotes_only := false
var _load_history := true
var _foreground := true

var _decimal_id := RegEx.create_from_string("^[1-9][0-9]{0,31}$")


static func instrument_type(symbol: String) -> String:
	var code := symbol.strip_edges().to_upper()
	if _spot_id.search(code) != null:
		return "SPOT"
	if _swap_id.search(code) != null:
		return "SWAP"
	if _future_id.search(code) != null:
		return "FUTURES"
	if _option_id.search(code) != null and code.get_slice("-", 3).to_float() > 0.0:
		return "OPTION"
	return ""


static func quotation_unit(symbol: String) -> String:
	var code := symbol.strip_edges().to_upper()
	var product := instrument_type(code)
	if product.is_empty():
		return ""
	var quote := code.get_slice("-", 1)
	if quote in ["USD_UM", "USD_UM_XPERP"]:
		return "USD"
	if quote == "USD" and product == "OPTION":
		return code.get_slice("-", 0)
	return quote


func set_foreground(value: bool) -> void:
	_foreground = value
	for sub: Subscription in [_trades, _quotes]:
		if sub != null:
			sub.foreground = value


func start(symbol: String, quotes_only: bool = false, load_history: bool = true, endpoints: Dictionary = {}) -> void:
	stop()
	_quotes_only = quotes_only
	_load_history = not quotes_only and load_history
	_symbol = symbol.strip_edges().to_upper()
	_product_type = instrument_type(_symbol)
	var region := OS.get_environment("MARKET_TAPE_OKX_REGION").strip_edges().to_lower()
	if region.is_empty():
		region = "global"
	if _product_type.is_empty():
		_fail_start("instrument_id", "请输入 OKX 现货、线性永续、线性交割或期权合约代码")
		return
	if endpoints.is_empty() and not DOMAINS.has(region):
		_fail_start("region", "区域配置可选 global、us 或 eea")
		return
	if endpoints.is_empty():
		var defaults: Array = DOMAINS[region]
		endpoints = {"rest": defaults[0], "business": defaults[1] + "/ws/v5/business",
			"public": defaults[1] + "/ws/v5/public"}
	var rest := str(endpoints.get("rest", "")).trim_suffix("/")
	var business := str(endpoints.get("business", ""))
	var public := str(endpoints.get("public", ""))
	if not rest.begins_with("https://") or not business.begins_with("wss://") or not public.begins_with("wss://"):
		_fail_start("endpoint", "行情地址无效，需要 HTTPS 与 WSS")
		return
	quantity_unit = _symbol.get_slice("-", 0)
	quote_size_unit = quantity_unit
	price_unit = quotation_unit(_symbol)
	_rest_base = rest
	if not _quotes_only:
		_trades = Subscription.new(OPTION_TRADE_CHANNEL, public) if _product_type == "OPTION" else Subscription.new(TRADE_CHANNEL, business)
	_quotes = Subscription.new(QUOTE_CHANNEL, public)
	set_foreground(_foreground)
	if _http == null:
		_http = HTTPRequest.new()
		_http.timeout = 10.0
		_http.use_threads = true
		_http.max_redirects = 0
		_http.body_size_limit = 512 * 1024
		add_child(_http)
		_http.request_completed.connect(_on_history_response)
	if _product_type != "SPOT":
		set_process(true)
		_request_instrument()
	else:
		_start_market()


func _start_market() -> void:
	if _load_history:
		var minutes_text := OS.get_environment("MARKET_TAPE_OKX_HISTORY_MINUTES")
		var minutes := clampi(minutes_text.to_int(), 1, 180) if minutes_text.is_valid_int() else 30
		_pending_from = maxi(_utc_ms() - minutes * 60_000, _history_floor_ms)
		_pending_at = Time.get_ticks_msec() + INITIAL_REST_WAIT_MS
	_active = true
	for sub: Subscription in [_trades, _quotes]:
		if sub != null:
			_connection_queue.append(sub)
	set_process(true)
	_publish_health()


func _fail_start(code: String, message: String) -> void:
	stop()
	_start_error_code = code
	_start_error = message
	if code not in ["instrument_id", "region", "endpoint"]:
		_metadata_state = "failed"
		_metadata_code = code
		_metadata_failure = message
	_publish_health()
	history_completed.emit({"ok": false, "initial": true, "count": 0, "truncated": false, "error": message,
		"symbol": _symbol, "source": "okx"})


func _request_instrument() -> void:
	_metadata_state = "connecting"
	_waiting_instrument = true
	var error := _http.request(_rest_base + _instrument_path(), ["Accept: application/json", "Cache-Control: no-cache"])
	if error != OK:
		_retry_instrument("request:%d" % error, "请求失败（%s）" % error_string(error))
	else:
		_publish_health()


func _instrument_path() -> String:
	var path := "/api/v5/public/instruments?instType=%s&instId=%s" % [_product_type, _symbol.uri_encode()]
	if _product_type == "OPTION":
		path += "&instFamily=" + _option_family().uri_encode()
	return path


func _option_family() -> String:
	return _symbol.get_slice("-", 0) + "-" + _symbol.get_slice("-", 1)


func _retry_instrument(code: String, message: String, wait_ms: int = 0) -> void:
	_waiting_instrument = false
	_metadata_state = "retrying"
	_metadata_code = code
	_metadata_failure = message
	_metadata_next_ms = Time.get_ticks_msec() + maxi(_metadata_retry_ms, wait_ms)
	_metadata_retry_ms = mini(_metadata_retry_ms * 2, MAX_RETRY_MS)
	_publish_health()


func _apply_instrument(payload: Variant) -> bool:
	if not payload is Dictionary or payload.get("code") != "0" or not payload.get("data") is Array:
		return false
	for row: Variant in payload.data:
		if not row is Dictionary or row.get("instId") != _symbol:
			continue
		if row.get("state") != "live" or row.get("instType") != _product_type or row.get("ctValCcy") != quantity_unit:
			return false
		var expected_contract := "inverse" if _product_type == "OPTION" and _symbol.get_slice("-", 1) == "USD" else "linear"
		if row.get("ctType") != expected_contract or row.get("settleCcy") != price_unit:
			return false
		var value := _wire_number(row.get("ctVal"))
		var raw_multiplier: Variant = row.get("ctMult", "")
		var multiplier := 1.0 if raw_multiplier == "" and _product_type != "OPTION" else _wire_number(raw_multiplier)
		if value <= 0.0 or multiplier <= 0.0 or not is_finite(value * multiplier):
			return false
		# Express fills and book sizes in the underlying unit while retaining the exchange contract counts.
		_contract_value = value * multiplier
		_history_floor_ms = _timestamp(row.get("preMktSwTime"))
		return true
	return false


func stop() -> void:
	_active = false
	is_streaming = false
	set_process(false)
	for sub: Subscription in [_trades, _quotes]:
		if sub != null:
			_connection_queue.erase(sub)
			sub.close()
	_trades = null
	_quotes = null
	if _http != null:
		_http.cancel_request()
	_pending_from = 0
	_pending_at = 0
	_repair_from = 0
	_stream_first_id = ""
	_last_stream_ts = 0
	_last_history_ts = 0
	_initial_done = false
	_fill = null
	_waiting_instrument = false
	_metadata_state = "idle"
	_metadata_code = ""
	_metadata_failure = ""
	_metadata_next_ms = 0
	_metadata_retry_ms = 1_000
	_start_error_code = ""
	_start_error = ""
	_history_status = ""
	_rest_base = ""
	_product_type = ""
	_contract_value = 1.0
	_history_floor_ms = 0
	_last_status = ""
	price_unit = ""
	quantity_unit = ""
	quote_size_unit = ""


func _exit_tree() -> void:
	stop()


func _process(_delta: float) -> void:
	var now := Time.get_ticks_msec()
	if not _active:
		if _metadata_state == "retrying" and now >= _metadata_next_ms:
			_request_instrument()
		return
	if _trades != null:
		_poll(_trades, now)
	if _quotes != null:
		_poll(_quotes, now)
	if _fill == null and _pending_from > 0 and now >= _pending_at:
		_fill = Backfill.new(_pending_from, not _initial_done, _stream_first_id)
		_fill.due = now
		_pending_from = 0
		_pending_at = 0
		_history_status = "正在补采历史"
		_publish_health()
	if _fill != null and _fill.due >= 0 and now >= _fill.due:
		_request_history_page()


static func _take_connection_slot(sub: Subscription, now: int) -> bool:
	if now < _next_connection_ms:
		return false
	var candidate: Subscription
	for pending: Subscription in _connection_queue:
		if pending.next_attempt > now:
			continue
		if candidate == null or (pending.foreground and not candidate.foreground):
			candidate = pending
		if candidate.foreground:
			break
	if candidate != sub:
		return false
	_connection_queue.erase(sub)
	_next_connection_ms = now + CONNECT_SPACING_MS
	return true


func _poll(sub: Subscription, now: int) -> void:
	if sub.socket == null:
		if not sub.disabled and now >= sub.next_attempt and _take_connection_slot(sub, now):
			sub.state = "connecting"
			sub.socket = WebSocketPeer.new()
			sub.socket.inbound_buffer_size = 4 * 1024 * 1024
			sub.socket.max_queued_packets = 2_048
			var error := sub.socket.connect_to_url(sub.url)
			if error != OK:
				_disconnected(sub, now, "无法建立连接（错误 %d）" % error, "connect:%d" % error)
			else:
				sub.deadline = now + SUBSCRIBE_TIMEOUT_MS
				sub.last_packet = now
				_publish_health()
		return
	sub.socket.poll()
	match sub.socket.get_ready_state():
		WebSocketPeer.STATE_CLOSED, WebSocketPeer.STATE_CLOSING:
			var close_code := sub.socket.get_close_code()
			var reason := "连接中断" if sub.sent else "无法建立网络连接"
			if close_code > 0:
				reason += "（%d）" % close_code
			_disconnected(sub, now, reason, "websocket:%d" % close_code)
			return
		WebSocketPeer.STATE_OPEN:
			if not sub.sent:
				var request := {"op": "subscribe", "args": [_subscription_arg(sub)]}
				var error := sub.socket.send_text(JSON.stringify(request))
				if error != OK:
					_disconnected(sub, now, "发送订阅失败", "subscribe_send:%d" % error)
					return
				sub.sent = true
				sub.state = "subscribing"
				sub.deadline = now + SUBSCRIBE_TIMEOUT_MS
				_publish_health()
				if sub.socket == null:
					return
			var available := mini(sub.socket.get_available_packet_count(), MAX_PACKETS_PER_FRAME)
			for _index in range(available):
				var packet := sub.socket.get_packet().get_string_from_utf8()
				sub.last_packet = now
				if packet == "pong":
					sub.pong_deadline = 0
				else:
					_handle_message(sub, JSON.parse_string(packet), now)
				if sub.socket == null:
					return
	if not sub.ready and now >= sub.deadline:
		_disconnected(sub, now, "订阅超时" if sub.sent else "建立连接超时",
			"subscribe_timeout" if sub.sent else "connect_timeout")
	elif sub.ready and sub.pong_deadline > 0 and now >= sub.pong_deadline:
		_disconnected(sub, now, "心跳超时", "pong_timeout")
	elif sub.ready and sub.pong_deadline == 0 and now - sub.last_packet >= PING_IDLE_MS:
		if sub.socket.send_text("ping") != OK:
			_disconnected(sub, now, "发送心跳失败", "ping_send")
		else:
			sub.pong_deadline = now + PONG_TIMEOUT_MS


func _subscription_arg(sub: Subscription) -> Dictionary:
	var arg := {"channel": sub.channel, "instId": _symbol}
	if sub.channel == OPTION_TRADE_CHANNEL:
		arg["instType"] = "OPTION"
	return arg


func _handle_message(sub: Subscription, payload: Variant, now: int) -> void:
	if not payload is Dictionary:
		return
	var info: Variant = payload.get("arg", {})
	var channel_matches: bool = info is Dictionary and info.get("channel") == sub.channel
	var instrument_matches: bool = channel_matches and info.get("instId") == _symbol
	match str(payload.get("event", "")):
		"subscribe":
			if instrument_matches and not sub.ready and not sub.disabled:
				_mark_ready(sub)
				_publish_health()
			return
		"error":
			var code := str(payload.get("code", "unknown"))
			sub.disabled = code in ["60008", "60012", "60013", "60018", "60028", "64001", "64002"]
			var reason := "订阅失败（%s）" % code
			var detail := str(payload.get("msg", "")).strip_edges().replace("\n", " ").replace("\r", " ").left(120)
			if not detail.is_empty():
				reason += " %s" % detail
			if code == "60014":
				_next_connection_ms = maxi(_next_connection_ms, now + RATE_LIMIT_WAIT_MS)
			_disconnected(sub, now, reason, code, RATE_LIMIT_WAIT_MS if code == "60014" else 0)
			return
		"notice":
			if str(payload.get("code", "")) == "64008":
				_disconnected(sub, now, "服务端维护通知", "64008")
			return
	var family_matches: bool = channel_matches and sub.channel == OPTION_TRADE_CHANNEL and not info.has("instId") \
		and info.get("instType") == "OPTION" and info.get("instFamily") == _option_family()
	if (not sub.ready and not sub.sent) or not (instrument_matches or family_matches) or not payload.get("data") is Array:
		return
	for row in payload.data:
		if not row is Dictionary:
			continue
		var record := _trade(row, "live") if sub == _trades else _quote(row)
		if record.is_empty():
			continue
		if sub.channel == OPTION_TRADE_CHANNEL and not sub.received_option_push:
			# OKX warns that the first option-trades push can be a cached prior print.
			sub.received_option_push = true
			continue
		if not sub.ready:
			# An empty book update can clear prices after an ACK, but cannot establish the channel by itself.
			if sub == _quotes and ((record.bid <= 0.0 and record.ask <= 0.0)
					or (record.bid > 0.0 and record.ask > 0.0 and record.bid >= record.ask)):
				continue
			_mark_ready(sub)
		var first_data := not sub.received_data
		sub.received_data = true
		sub.last_data_ts = maxi(sub.last_data_ts, record.ts)
		record["received_ts"] = _utc_ms()
		if first_data:
			_publish_health()
		if sub == _trades:
			_on_live_trade(record, now)
		elif sub == _quotes:
			quote_received.emit(record)
		if sub != _trades and sub != _quotes:
			return


func _mark_ready(sub: Subscription) -> void:
	_connection_queue.erase(sub)
	sub.ready = true
	sub.state = "online"
	sub.code = ""
	sub.failure = ""
	sub.retry_ms = 1_000
	if sub == _trades or _quotes_only:
		is_streaming = true


func _disconnected(sub: Subscription, now: int, reason: String, code: String = "", wait_ms: int = 0) -> void:
	var was_ready := sub.ready
	if sub == _trades:
		if was_ready and _load_history:
			var gap_start := maxi(1, _last_stream_ts) if _last_stream_ts > 0 else _utc_ms()
			_repair_from = mini(_repair_from, gap_start) if _repair_from > 0 else gap_start
		is_streaming = false
		_stream_first_id = ""
	elif _quotes_only:
		is_streaming = false
	sub.close()
	sub.code = code
	sub.failure = reason
	sub.state = "failed" if sub.disabled else "retrying"
	sub.next_attempt = now + maxi(wait_ms, sub.retry_ms)
	sub.retry_ms = mini(sub.retry_ms * 2, MAX_RETRY_MS)
	_connection_queue.erase(sub)
	if not sub.disabled:
		_connection_queue.append(sub)
	if was_ready:
		market_gap.emit()
	_publish_health()


func _on_live_trade(trade: Dictionary, now: int) -> void:
	if not _load_history:
		trade_received.emit(trade)
		return
	if _stream_first_id.is_empty():
		_stream_first_id = trade.trade_id
		if _repair_from > 0:
			_queue_history(_repair_from, now)
			_repair_from = 0
		elif _pending_from > 0:
			_pending_at = now
		elif _fill != null and _fill.initial and _fill.pages == 0:
			_fill.join_id = _stream_first_id
		elif _fill != null and _fill.initial:
			_queue_history(_fill.head_ms if _fill.head_ms > 0 else trade.ts, now)
		elif _initial_done:
			_queue_history(_last_history_ts if _last_history_ts > 0 else trade.ts - 5_000, now)
	_last_stream_ts = maxi(_last_stream_ts, trade.ts)
	trade_received.emit(trade)


func _queue_history(from_ms: int, now: int) -> void:
	from_ms = maxi(from_ms, _history_floor_ms)
	_pending_from = mini(_pending_from, from_ms) if _pending_from > 0 else from_ms
	_pending_at = now


func _request_history_page() -> void:
	_fill.due = -1
	var path := "/api/v5/market/trades?instId=%s&limit=%d" % [_symbol.uri_encode(), RECENT_PAGE_SIZE]
	if not _fill.cursor.is_empty():
		path = "/api/v5/market/history-trades?instId=%s&type=1&limit=%d&after=%s" % [
			_symbol.uri_encode(), HISTORY_PAGE_SIZE, _fill.cursor]
	var error := _http.request(_rest_base + path,
		["Accept: application/json", "Cache-Control: no-cache"])
	if error != OK:
		_retry_history("请求失败（%s）" % error_string(error), true)


func _on_history_response(result: int, status: int, _headers: PackedStringArray, body: PackedByteArray) -> void:
	if _waiting_instrument:
		_on_instrument_response(result, status, body)
		return
	if not _active or _fill == null:
		return
	if result != HTTPRequest.RESULT_SUCCESS:
		_retry_history("连接失败（%d）" % result, true)
		return
	if status != 200:
		_retry_history("HTTP %d" % status, status == 429 or status >= 500)
		return
	var payload: Variant = JSON.parse_string(body.get_string_from_utf8())
	if not payload is Dictionary or not payload.get("data") is Array or str(payload.get("code")) != "0":
		var code := str(payload.get("code", "格式无效")) if payload is Dictionary else "格式无效"
		_retry_history("接口返回 %s" % code, code in ["50011", "50040"])
		return
	var page_size := RECENT_PAGE_SIZE if _fill.cursor.is_empty() else HISTORY_PAGE_SIZE
	_handle_history_page(payload.data, Time.get_ticks_msec(), page_size)


func _on_instrument_response(result: int, status: int, body: PackedByteArray) -> void:
	_waiting_instrument = false
	if result != HTTPRequest.RESULT_SUCCESS:
		var message := "连接失败（%d）" % result
		match result:
			HTTPRequest.RESULT_CANT_RESOLVE:
				message = "无法解析合约接口域名"
			HTTPRequest.RESULT_TLS_HANDSHAKE_ERROR:
				message = "合约接口 TLS 握手失败"
			HTTPRequest.RESULT_TIMEOUT:
				message = "合约规格请求超时"
		_retry_instrument("http_request:%d" % result, message)
		return
	if status != 200:
		var code := "http:%d" % status
		if status == 408 or status == 429 or status >= 500:
			_retry_instrument(code, "HTTP %d" % status, RATE_LIMIT_WAIT_MS if status == 429 else 0)
		else:
			_fail_start(code, "合约规格请求失败（HTTP %d）" % status)
		return
	var payload: Variant = JSON.parse_string(body.get_string_from_utf8())
	if not payload is Dictionary or not payload.has("code"):
		_retry_instrument("metadata_response", "合约规格接口响应无效")
		return
	var code := str(payload.code)
	var transient := code in ["50011", "50013", "50026", "50040"]
	if transient:
		_retry_instrument(code, "接口返回 %s" % code, RATE_LIMIT_WAIT_MS if code in ["50011", "50040"] else 0)
	elif code == "0" and not payload.get("data") is Array:
		_retry_instrument("metadata_response", "合约规格接口缺少数据")
	elif _apply_instrument(payload):
		_metadata_state = "online"
		_metadata_code = ""
		_metadata_failure = ""
		_start_market()
	else:
		var error := "metadata_instrument" if code == "0" else code
		_fail_start(error, "未能校验该区域的 %s 合约规格（%s）" % [_product_type, _symbol])


func _handle_history_page(rows: Array, now: int, page_size: int = HISTORY_PAGE_SIZE) -> void:
	var page: Array[Dictionary] = []
	for row in rows:
		if not row is Dictionary:
			continue
		var trade := _trade(row, "history")
		if not trade.is_empty():
			page.append(trade)
	if not rows.is_empty() and page.is_empty():
		_finish_history("无有效成交记录", true)
		return
	page.sort_custom(func(a: Dictionary, b: Dictionary) -> bool: return _id_less(b.trade_id, a.trade_id))
	if not _fill.cursor.is_empty():
		var next_page: Array[Dictionary] = []
		for trade in page:
			if _id_less(trade.trade_id, _fill.cursor):
				next_page.append(trade)
		if not page.is_empty() and next_page.is_empty():
			_finish_history("历史分页未前进", true)
			return
		page = next_page
	if _fill.pages == 0 and not _fill.join_id.is_empty():
		var joined: bool = not page.is_empty() and not _id_less(page.front().trade_id, _fill.join_id)
		if not joined and _fill.head_retries < 3:
			_fill.head_retries += 1
			_fill.due = now + 700 * _fill.head_retries
			return
		_fill.confirmed_join = joined
	if page.is_empty():
		_finish_history("" if rows.is_empty() else "历史分页为空", not _fill.confirmed_join)
		return

	var fill := _fill
	fill.pages += 1
	fill.retries = 0
	if fill.head_ms == 0:
		fill.head_ms = page.front().ts
	var reached_start := false
	var previous_count := fill.delivered
	# Publish each page as it arrives. The shared model merges earlier pages by timestamp.
	for index in range(page.size() - 1, -1, -1):
		var trade: Dictionary = page[index]
		if trade.ts <= fill.start_ms:
			reached_start = true
		if trade.ts < fill.start_ms:
			continue
		# The socket already delivered prints from the join ID onwards.
		if fill.confirmed_join and not fill.join_id.is_empty() and not _id_less(trade.trade_id, fill.join_id):
			continue
		fill.oldest_ms = trade.ts if fill.oldest_ms == 0 else mini(fill.oldest_ms, trade.ts)
		fill.delivered += 1
		trade_received.emit(trade)
		if _fill != fill:
			return
	fill.cursor = page.back().trade_id
	if reached_start or rows.size() < page_size:
		_finish_history("", not fill.confirmed_join)
	elif fill.pages >= MAX_HISTORY_PAGES:
		_finish_history("", true)
	else:
		fill.due = now + HISTORY_PAUSE_MS
		if floori(fill.delivered / 1_000.0) > floori(previous_count / 1_000.0):
			_history_status = "正在补采历史（%d 笔）" % fill.delivered
			_publish_health()


func _retry_history(detail: String, retryable: bool) -> void:
	if retryable and _fill.retries < 2:
		_fill.retries += 1
		_fill.due = Time.get_ticks_msec() + 600 * _fill.retries
		return
	_finish_history(detail, true)


func _finish_history(error: String, truncated: bool) -> void:
	var completed := _fill
	var info := {
		"ok": error.is_empty(), "initial": completed.initial, "count": completed.delivered,
		"truncated": truncated, "from_ms": completed.start_ms, "through_ms": completed.head_ms,
		"oldest_ms": completed.oldest_ms, "error": error, "symbol": _symbol, "source": "okx",
	}
	_last_history_ts = maxi(_last_history_ts, completed.head_ms)
	_initial_done = true
	_fill = null
	var message := "历史已加载 %d 笔" % info.count if info.initial else "断线补采 %d 笔" % info.count
	if not info.ok:
		message = "历史补采失败（%s）" % info.error
	elif info.truncated:
		message += " · 覆盖不完整"
	_history_status = message
	_publish_health()
	history_completed.emit(info)


func _trade(row: Dictionary, origin: String) -> Dictionary:
	if row.get("instId") != _symbol:
		return {}
	var id: Variant = row.get("tradeId")
	var timestamp := _timestamp(row.get("ts"))
	var price := _wire_number(row.get("px"))
	var wire_size := _wire_number(row.get("sz"))
	var size := wire_size * _contract_value
	var side: Variant = row.get("side")
	if not id is String or _decimal_id.search(id) == null or timestamp == 0 			or price <= 0.0 or size <= 0.0 or not is_finite(price * size) or side not in ["buy", "sell"]:
		return {}
	var trade := {
		"id": "OKX:%s:%s" % [_symbol, id], "trade_id": id, "ts": timestamp, "price": price,
		"size": size, "side": 1 if side == "buy" else -1, "source": origin,
	}
	if _product_type in ["SWAP", "FUTURES", "OPTION"]:
		trade.contracts = wire_size
	return trade


func _quote(row: Dictionary) -> Dictionary:
	if row.has("instId") and row.get("instId") != _symbol:
		return {}
	var timestamp := _timestamp(row.get("ts"))
	var bid := _quote_level(row.get("bids"))
	var ask := _quote_level(row.get("asks"))
	var bid_size := bid[1] * _contract_value
	var ask_size := ask[1] * _contract_value
	if timestamp == 0 or bid[0] < 0.0 or ask[0] < 0.0 or not is_finite(bid_size) or not is_finite(ask_size):
		return {}
	var quote := {
		"ts": timestamp, "bid": bid[0], "ask": ask[0], "bid_size": bid_size, "ask_size": ask_size, "source": "live",
	}
	if _product_type in ["SWAP", "FUTURES", "OPTION"]:
		quote.bid_contracts = bid[1]
		quote.ask_contracts = ask[1]
	return quote


static func _quote_level(levels: Variant) -> Array[float]:
	if not levels is Array:
		return [-1.0, -1.0]
	if levels.is_empty():
		return [0.0, 0.0]
	var level: Variant = levels.front()
	if not level is Array or level.size() < 2:
		return [-1.0, -1.0]
	var price := _wire_number(level[0])
	var size := _wire_number(level[1])
	if not is_finite(price) or not is_finite(size) or price <= 0.0 or size < 0.0:
		return [-1.0, -1.0]
	return [price, size]


static func _timestamp(value: Variant) -> int:
	if not value is String or not value.is_valid_int():
		return 0
	var timestamp: int = value.to_int()
	return timestamp if timestamp > 0 and timestamp <= MAX_TIME_MS else 0


static func _wire_number(value: Variant) -> float:
	if not value is String or not value.is_valid_float():
		return -1.0
	var number: float = value.to_float()
	return number if is_finite(number) else -1.0


static func _id_less(left: String, right: String) -> bool:
	if left.length() != right.length():
		return left.length() < right.length()
	return left < right


static func _utc_ms() -> int:
	return roundi(Time.get_unix_time_from_system() * 1_000.0)


func public_sampling_context() -> Dictionary:
	return {"rest": _rest_base, "can_sample": _active}


func connection_health() -> Dictionary:
	var now := Time.get_ticks_msec()
	var trade := _channel_health(_trades, "逐笔成交", now)
	var quote := _channel_health(_quotes, "买一卖一", now)
	var metadata := {"state": _metadata_state, "code": _metadata_code, "message": _metadata_failure,
		"retry_in_ms": maxi(_metadata_next_ms - now, 0) if _metadata_state == "retrying" else 0}
	var main := quote if _quotes_only else trade
	var state: String = main.state
	var code: String = main.code
	var summary := PackedStringArray()
	if not _start_error.is_empty():
		state = "failed"
		code = _start_error_code
		summary.append(_start_error)
	elif not _active and _metadata_state != "idle":
		state = "retrying" if _metadata_state == "retrying" else "metadata"
		code = _metadata_code
		var message := "正在读取合约规格"
		if not _metadata_failure.is_empty():
			message += "（上次%s，自动重试）" % _metadata_failure
		summary.append(message)
	elif _active:
		if _trades != null:
			summary.append(trade.message)
		summary.append(quote.message)
	if not _history_status.is_empty():
		summary.append(_history_status)
	var message := "OKX · " + " · ".join(summary) if not summary.is_empty() else ""
	return {"state": state, "code": code, "trade": trade, "quote": quote, "metadata": metadata,
		"message": message, "history": _history_status, "symbol": _symbol}


static func _channel_health(sub: Subscription, label: String, now: int) -> Dictionary:
	if sub == null:
		return {"state": "idle", "code": "", "message": "", "retry_in_ms": 0, "last_data_ts": 0, "has_data": false}
	var message: String
	match sub.state:
		"queued":
			message = label + "等待连接"
		"connecting":
			message = label + "正在连接"
		"subscribing":
			message = label + "正在订阅"
		"online":
			message = label + ("已接收" if sub.received_data else "已订阅，等待首条数据")
		"retrying":
			message = "%s%s，自动重连" % [label, sub.failure]
		"failed":
			message = "%s%s" % [label, sub.failure]
	if sub.state in ["connecting", "subscribing"] and not sub.failure.is_empty():
		message += "（上次%s）" % sub.failure
	return {"state": sub.state, "code": sub.code, "message": message,
		"retry_in_ms": maxi(sub.next_attempt - now, 0) if sub.state == "retrying" else 0,
		"last_data_ts": sub.last_data_ts, "has_data": sub.received_data}


func _publish_health() -> void:
	var health := connection_health()
	_status(health.message)
	connection_health_changed.emit(health)


func _status(message: String) -> void:
	if message != _last_status:
		_last_status = message
		status_changed.emit(message)
