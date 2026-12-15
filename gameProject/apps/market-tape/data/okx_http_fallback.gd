extends Node

signal trade_received(trade: Dictionary)
signal quote_received(quote: Dictionary)
signal state_changed(status: Dictionary)

const OKXFeed := preload("res://data/okx_feed.gd")
const START_DELAY_MS := 7_000
const POLL_INTERVAL_MS := 5_000
const MAX_RETRY_MS := 30_000
const REQUEST_TIMEOUT_SECONDS := 6.0
const TRADE_LIMIT := 100

enum Request { NONE, TRADES, TICKER }

var _feed: Node
var _symbol := ""
var _http: HTTPRequest
var _phase := Request.NONE
var _next_attempt := 0
var _retry_ms := POLL_INTERVAL_MS
var _round_has_trades := false
var _stream_available := false
var _status := {"state": "idle", "message": ""}


func start(feed: Node, symbol: String) -> void:
	_feed = feed
	_symbol = symbol
	_next_attempt = Time.get_ticks_msec() + START_DELAY_MS
	_retry_ms = POLL_INTERVAL_MS
	_feed.connection_health_changed.connect(_on_connection_health)
	_on_connection_health(_feed.connection_health())
	if _http == null:
		_http = HTTPRequest.new()
		_http.use_threads = true
		_http.timeout = REQUEST_TIMEOUT_SECONDS
		_http.max_redirects = 0
		_http.body_size_limit = 256 * 1024
		add_child(_http)
		_http.request_completed.connect(_on_response)


func _process(_delta: float) -> void:
	if not is_instance_valid(_feed) or _http == null:
		return
	var context: Dictionary = _feed.public_sampling_context()
	if _stream_available or not context.can_sample:
		_reset_after_stream()
		return
	if _phase == Request.NONE and Time.get_ticks_msec() >= _next_attempt:
		_round_has_trades = false
		if _status.state == "idle":
			_set_state("waiting", "正在检测 OKX HTTPS 行情")
		_request(Request.TRADES, str(context.rest))


func _on_connection_health(health: Dictionary) -> void:
	var trade: Dictionary = health.get("trade", {})
	_stream_available = trade.get("state") == "online" and bool(trade.get("has_data", false)) \
		or has_streaming_option_book(_symbol, health)


static func has_streaming_option_book(symbol: String, health: Dictionary) -> bool:
	if OKXFeed.instrument_type(symbol) != "OPTION":
		return false
	var trade: Dictionary = health.get("trade", {})
	var quote: Dictionary = health.get("quote", {})
	return trade.get("state") == "online" and quote.get("state") == "online" and bool(quote.get("has_data", false))


func _reset_after_stream() -> void:
	if _phase != Request.NONE:
		_http.cancel_request()
		_phase = Request.NONE
	_retry_ms = POLL_INTERVAL_MS
	_next_attempt = Time.get_ticks_msec() + START_DELAY_MS
	_set_state("idle", "")


func _request(phase: Request, base: String) -> void:
	_phase = phase
	var path := "/api/v5/market/ticker?instId=%s" % _symbol.uri_encode()
	if phase == Request.TRADES:
		path = "/api/v5/market/trades?instId=%s&limit=%d" % [_symbol.uri_encode(), TRADE_LIMIT]
	var error := _http.request(base + path, ["Accept: application/json", "Cache-Control: no-cache"])
	if error != OK:
		_finish_failed("发送请求失败（%s）" % error_string(error))


func _on_response(result: int, code: int, _headers: PackedStringArray, body: PackedByteArray) -> void:
	if _phase == Request.NONE or not is_instance_valid(_feed):
		return
	var context: Dictionary = _feed.public_sampling_context()
	if _stream_available or not context.can_sample:
		_reset_after_stream()
		return
	if result != HTTPRequest.RESULT_SUCCESS or code != 200:
		var reason := _request_error(result, code)
		if _phase == Request.TICKER and _round_has_trades:
			_finish_sample("HTTPS 成交采样正常，报价采样失败（%s）" % reason)
		else:
			_finish_failed(reason)
		return
	var payload: Variant = JSON.parse_string(body.get_string_from_utf8())
	if not payload is Dictionary or str(payload.get("code")) != "0" or not payload.get("data") is Array:
		var error := str(payload.get("code", "格式无效")) if payload is Dictionary else "格式无效"
		if _phase == Request.TICKER and _round_has_trades:
			_finish_sample("HTTPS 成交采样正常，报价接口返回 %s" % error)
		else:
			_finish_failed("行情接口返回 %s" % error)
		return
	if _phase == Request.TRADES:
		_accept_trades(payload.data)
		if _round_has_trades:
			_set_state("active", "HTTPS 成交采样，每 5 秒查询，成交可能缺笔")
		_request(Request.TICKER, str(context.rest))
		return
	var got_quote := _accept_quote(payload.data)
	if _round_has_trades or got_quote:
		_finish_sample("HTTPS 行情采样，每 5 秒查询，成交可能缺笔")
	else:
		_finish_failed("接口可达，暂未返回有效成交或报价")


func _accept_trades(rows: Array) -> void:
	for index in range(rows.size() - 1, -1, -1):
		var row: Variant = rows[index]
		if not row is Dictionary:
			continue
		var trade: Dictionary = _feed._trade(row, "rest_poll")
		if not trade.is_empty():
			_round_has_trades = true
			trade_received.emit(trade)


func _accept_quote(rows: Array) -> bool:
	for row: Variant in rows:
		if not row is Dictionary or row.get("instId") != _symbol:
			continue
		var bid: Array = [[row.get("bidPx"), row.get("bidSz")]] if str(row.get("bidPx", "")) != "" else []
		var ask: Array = [[row.get("askPx"), row.get("askSz")]] if str(row.get("askPx", "")) != "" else []
		if bid.is_empty() and ask.is_empty():
			continue
		var quote: Dictionary = _feed._quote({"ts": row.get("ts"), "bids": bid, "asks": ask})
		if not quote.is_empty():
			quote["source"] = "rest_poll"
			quote_received.emit(quote)
			return true
	return false


func _finish_sample(message: String) -> void:
	_phase = Request.NONE
	_next_attempt = Time.get_ticks_msec() + POLL_INTERVAL_MS
	_retry_ms = POLL_INTERVAL_MS
	_set_state("active", message)


func _finish_failed(reason: String) -> void:
	_phase = Request.NONE
	var delay := _retry_ms
	_next_attempt = Time.get_ticks_msec() + delay
	_retry_ms = mini(_retry_ms * 2, MAX_RETRY_MS)
	_set_state("unreachable", "HTTPS 采样暂不可用（%s），%d 秒后重试" % [reason, delay / 1_000])


func _set_state(kind: String, message: String) -> void:
	if _status.state != kind or _status.message != message:
		_status = {"state": kind, "message": message}
		state_changed.emit(_status)


static func _request_error(result: int, code: int) -> String:
	match result:
		HTTPRequest.RESULT_SUCCESS:
			return "HTTP %d" % code
		HTTPRequest.RESULT_CANT_RESOLVE:
			return "域名解析失败"
		HTTPRequest.RESULT_CANT_CONNECT:
			return "无法连接"
		HTTPRequest.RESULT_TLS_HANDSHAKE_ERROR:
			return "TLS 握手失败"
		HTTPRequest.RESULT_TIMEOUT:
			return "请求超时"
		_:
			return "网络错误 %d" % result
