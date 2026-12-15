extends Node

signal quote_received(quote: Dictionary)
signal trade_received(trade: Dictionary)
signal status_changed(message: String)
signal market_gap

const OKXFeed := preload("res://data/okx_feed.gd")
const AShareFeed := preload("res://data/ashare_feed.gd")
const AlpacaFeed := preload("res://data/feed.gd")
const ALPACA_URL := "https://data.alpaca.markets/v2/stocks/quotes/latest?symbols=%s&feed=%s"
const POLL_MS := 1_000
const RETRY_START_MS := 5_000
const MAX_RETRY_MS := 60_000
const US_SYMBOL := "^[A-Z][A-Z0-9]{0,5}([.-][A-Z0-9]{1,5})?$"

var _adapter: Node
var _http: HTTPRequest
var _headers := PackedStringArray()
var _provider := ""
var _symbol := ""
var _url := ""
var _next_at := -1
var _retry_ms := RETRY_START_MS
var _last_status := ""
var _last_quote := {}


func start(instrument: Dictionary, include_trades: bool = false, okx_endpoints: Dictionary = {}) -> void:
	stop()
	_provider = str(instrument.get("provider", ""))
	_symbol = str(instrument.get("symbol", "")).strip_edges().to_upper()
	match _provider:
		"okx":
			_start_adapter(OKXFeed.new(), include_trades, okx_endpoints)
		"ashare":
			_start_adapter(AShareFeed.new())
		"alpaca":
			_start_alpaca()
		_:
			_status("不支持此标的的关注报价来源")


func stop() -> void:
	set_process(false)
	_next_at = -1
	_retry_ms = RETRY_START_MS
	_headers.clear()
	_last_status = ""
	_last_quote = {}
	if is_instance_valid(_adapter):
		var adapter := _adapter
		_adapter = null
		adapter.stop()
		adapter.queue_free()
	if is_instance_valid(_http):
		var request := _http
		_http = null
		request.cancel_request()
		request.queue_free()


func _exit_tree() -> void:
	stop()


func _start_adapter(adapter: Node, include_trades: bool = false, okx_endpoints: Dictionary = {}) -> void:
	_adapter = adapter
	add_child(adapter)
	adapter.quote_received.connect(_on_adapter_quote.bind(adapter))
	adapter.status_changed.connect(_on_adapter_status.bind(adapter))
	if _provider == "okx":
		adapter.set_foreground(false)
		adapter.market_gap.connect(_on_adapter_gap.bind(adapter))
		if include_trades:
			adapter.trade_received.connect(_on_adapter_trade.bind(adapter))
		adapter.start(_symbol, not include_trades, false, okx_endpoints)
	else:
		adapter.start(_symbol, true)


func _on_adapter_gap(adapter: Node) -> void:
	if adapter == _adapter:
		market_gap.emit()


func _on_adapter_trade(trade: Dictionary, adapter: Node) -> void:
	if adapter == _adapter:
		trade_received.emit(trade)


func _on_adapter_quote(quote: Dictionary, adapter: Node) -> void:
	if adapter == _adapter:
		_accept_quote(quote)


func _on_adapter_status(message: String, adapter: Node) -> void:
	if adapter == _adapter:
		_status(message)


func _start_alpaca() -> void:
	var feed := OS.get_environment("MARKET_TAPE_ALPACA_FEED").strip_edges().to_lower()
	if feed.is_empty():
		feed = "iex"
	if RegEx.create_from_string(US_SYMBOL).search(_symbol) == null or feed not in ["iex", "sip"]:
		_status("Alpaca · 股票代码或报价来源无效")
		return
	var key := OS.get_environment("APCA_API_KEY_ID")
	var secret := OS.get_environment("APCA_API_SECRET_KEY")
	if key.is_empty() or secret.is_empty():
		_status("Alpaca · 缺少 API 凭据")
		return
	_headers = PackedStringArray([
		"Accept: application/json", "APCA-API-KEY-ID: " + key, "APCA-API-SECRET-KEY: " + secret,
	])
	_url = ALPACA_URL % [_symbol.uri_encode(), feed]
	_http = HTTPRequest.new()
	_http.timeout = 8.0
	_http.use_threads = true
	_http.max_redirects = 0
	_http.body_size_limit = 64 * 1024
	add_child(_http)
	_http.request_completed.connect(_on_alpaca_response.bind(_http))
	_next_at = Time.get_ticks_msec() + absi(hash(_symbol)) % 1_000
	set_process(true)
	_status("Alpaca %s · 正在读取最新报价" % feed.to_upper())


func _process(_delta: float) -> void:
	if _next_at < 0 or Time.get_ticks_msec() < _next_at:
		return
	_next_at = -1
	if _http.request(_url, _headers) != OK:
		_retry("Alpaca · 报价请求失败，等待重试")


func _on_alpaca_response(result: int, code: int, headers: PackedStringArray,
		body: PackedByteArray, request: HTTPRequest) -> void:
	if request != _http:
		return
	if result != HTTPRequest.RESULT_SUCCESS:
		_retry("Alpaca · 报价连接暂不可用，等待重试")
		return
	if code == 401 or code == 403:
		set_process(false)
		_headers.clear()
		_status("Alpaca · 请检查 API 凭据与报价权限")
		return
	if code == 429:
		_retry("Alpaca · 报价请求已限流，等待重试", _rate_limit_wait(headers, _utc_ms()))
		return
	if code != 200:
		_retry("Alpaca · 报价暂不可用（HTTP %d）" % code)
		return
	_retry_ms = RETRY_START_MS
	_next_at = Time.get_ticks_msec() + POLL_MS
	var quote := _alpaca_quote(JSON.parse_string(body.get_string_from_utf8()), _symbol)
	if quote.is_empty():
		_status("Alpaca · 等待双边报价")
		return
	_status("Alpaca · 最新报价每秒轮询")
	if request == _http:
		_accept_quote(quote)


func _retry(message: String, minimum_ms: int = 0) -> void:
	_next_at = Time.get_ticks_msec() + maxi(_retry_ms, minimum_ms)
	_retry_ms = mini(_retry_ms * 2, MAX_RETRY_MS)
	_status(message)


static func _rate_limit_wait(headers: PackedStringArray, now_ms: int) -> int:
	var retry := 0
	for header in headers:
		var value := header.get_slice(":", 1).strip_edges()
		if not value.is_valid_int() or value.to_int() < 0:
			continue
		match header.get_slice(":", 0).to_lower():
			"retry-after":
				retry = maxi(retry, mini(value.to_int(), 3_600) * 1_000)
			"x-ratelimit-reset":
				retry = maxi(retry, (mini(value.to_int(), 253_402_300_799) * 1_000) - now_ms + 250)
	return clampi(retry, 0, 3_600_000)


static func _alpaca_quote(payload: Variant, symbol: String) -> Dictionary:
	if not payload is Dictionary or not payload.get("quotes") is Dictionary:
		return {}
	var row: Variant = payload.quotes.get(symbol)
	if not row is Dictionary:
		return {}
	var stamp := AlpacaFeed.parse_market_time(str(row.get("t", "")))
	if stamp.is_empty() or stamp[0] <= 0:
		return {}
	var quote := {"ts": stamp[0], "sub_ms": stamp[1], "bid": row.get("bp"), "ask": row.get("ap"),
		"bid_size": row.get("bs"), "ask_size": row.get("as"), "source": "alpaca_rest"}
	return quote if _has_two_sides(quote) else {}


func _accept_quote(raw_quote: Dictionary) -> void:
	if not _has_two_sides(raw_quote):
		return
	var raw_stamp: Variant = raw_quote.get("ts")
	var raw_fraction: Variant = raw_quote.get("sub_ms", 0)
	if not (raw_stamp is int or raw_stamp is float) or not is_finite(float(raw_stamp)):
		return
	if not (raw_fraction is int or raw_fraction is float) or not is_finite(float(raw_fraction)):
		return
	var stamp := int(raw_stamp)
	var fraction := int(raw_fraction)
	if stamp <= 0 or fraction < 0 or fraction >= 1_000_000:
		return
	if not _last_quote.is_empty():
		if stamp < _last_quote.ts or (stamp == _last_quote.ts and fraction < _last_quote.sub_ms):
			return
		if (stamp == _last_quote.ts and fraction == _last_quote.sub_ms
				and raw_quote.bid == _last_quote.bid and raw_quote.ask == _last_quote.ask
				and raw_quote.bid_size == _last_quote.bid_size and raw_quote.ask_size == _last_quote.ask_size):
			return
	var quote := raw_quote.duplicate()
	quote["provider"] = _provider
	quote["symbol"] = _symbol
	quote["ts"] = stamp
	quote["sub_ms"] = fraction
	quote["received_ts"] = int(raw_quote.get("received_ts", _utc_ms()))
	quote["time_basis"] = raw_quote.get("time_basis", "exchange")
	quote.make_read_only()
	_last_quote = quote
	quote_received.emit(quote)


static func _has_two_sides(quote: Dictionary) -> bool:
	for field in ["bid", "ask", "bid_size", "ask_size"]:
		var value: Variant = quote.get(field)
		if not (value is int or value is float) or not is_finite(float(value)) or float(value) <= 0.0:
			return false
	return quote.ask >= quote.bid


static func _utc_ms() -> int:
	return roundi(Time.get_unix_time_from_system() * 1_000.0)


func _status(message: String) -> void:
	if message != _last_status:
		_last_status = message
		status_changed.emit(message)
