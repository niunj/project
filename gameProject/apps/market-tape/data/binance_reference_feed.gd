extends Node

signal trade_received(trade: Dictionary)
signal status_changed(message: String)

const SPOT_STREAM := "wss://data-stream.binance.vision/ws/"
const FUTURES_STREAM := "wss://fstream.binance.com/market/ws/"
const FUTURES_SYMBOLS := {
	"BTC-USDT-SWAP": "BTCUSDT",
	"ETH-USDT-SWAP": "ETHUSDT",
	"ETC-USDT-SWAP": "ETCUSDT",
	"SOL-USDT-SWAP": "SOLUSDT",
	"XRP-USDT-SWAP": "XRPUSDT",
	"DOGE-USDT-SWAP": "DOGEUSDT",
	"ADA-USDT-SWAP": "ADAUSDT",
	"LINK-USDT-SWAP": "LINKUSDT",
	# Binance renamed its Anthropic Pre-IPO contract to ANTUSDT on 2026-11-17.
	"ANTHROPIC-USDT-SWAP": "ANTUSDT",
}
const SPOT_BASES := ["BTC", "ETH", "ETC", "SOL", "XRP", "DOGE", "ADA", "LINK", "AVAX", "DOT",
	"LTC", "BCH", "TRX", "TON", "UNI", "SUI", "APT", "PEPE", "SHIB", "AAVE", "NEAR"]
const CONNECTION_TIMEOUT_MS := 15_000
const QUIET_TIMEOUT_MS := 120_000
const MAX_PACKET_AGE_MS := 120_000
const MAX_CLOCK_SKEW_MS := 5_000
const MAX_PACKETS_PER_FRAME := 256
const MAX_RETRY_MS := 30_000

static var _wire_ids := RegEx.create_from_string('("(?:t|a)"\\s*:\\s*)([0-9]+)(\\s*[,}])')
static var _decimal_id := RegEx.create_from_string("^(?:0|[1-9][0-9]{0,19})$")

var is_streaming := false

var _route := {}
var _socket: WebSocketPeer
var _active := false
var _next_attempt := 0
var _retry_ms := 1_000
var _connect_deadline := 0
var _last_packet_at := 0
var _last_wire_id := ""
var _last_status := ""


static func mapping(okx_symbol: String) -> Dictionary:
	var symbol := okx_symbol.strip_edges().to_upper()
	var futures_symbol: String = FUTURES_SYMBOLS.get(symbol, "")
	if not futures_symbol.is_empty():
		return {"okx_symbol": symbol, "symbol": futures_symbol, "market": "usdm",
			"url": FUTURES_STREAM + futures_symbol.to_lower() + "@aggTrade", "event": "aggTrade", "id_field": "a"}
	var base := symbol.trim_suffix("-USDT")
	if not symbol.ends_with("-USDT") or base not in SPOT_BASES:
		return {}
	var pair := base + "USDT"
	return {"okx_symbol": symbol, "symbol": pair, "market": "spot",
		"url": SPOT_STREAM + pair.to_lower() + "@trade", "event": "trade", "id_field": "t"}


func start(instrument: Dictionary) -> void:
	stop()
	if instrument.get("provider", "okx") == "okx":
		_route = mapping(str(instrument.get("symbol", "")))
	if _route.is_empty():
		_status("Binance 参考 · 此标的暂无已匹配交易对")
		return
	_active = true
	_next_attempt = Time.get_ticks_msec()
	set_process(true)
	_status("Binance 参考 · 正在连接 " + _route.symbol)


func stop() -> void:
	_active = false
	is_streaming = false
	set_process(false)
	_close_socket()
	_route = {}
	_next_attempt = 0
	_retry_ms = 1_000
	_connect_deadline = 0
	_last_packet_at = 0
	_last_wire_id = ""
	_last_status = ""


func _exit_tree() -> void:
	stop()


func _process(_delta: float) -> void:
	if not _active:
		return
	var now := Time.get_ticks_msec()
	if _socket == null:
		if now >= _next_attempt:
			_connect(now)
		return

	var socket := _socket
	socket.poll()
	match socket.get_ready_state():
		WebSocketPeer.STATE_CONNECTING:
			if now >= _connect_deadline:
				_retry("连接超时", now)
		WebSocketPeer.STATE_OPEN:
			if _connect_deadline != 0:
				_connect_deadline = 0
				_status("Binance 参考 · %s 已连接，等待成交" % _route.symbol)
				if socket != _socket:
					return
			var available := mini(socket.get_available_packet_count(), MAX_PACKETS_PER_FRAME)
			for _index in range(available):
				var packet := socket.get_packet()
				if socket.was_string_packet():
					_on_packet(packet.get_string_from_utf8(), _utc_ms(), now)
				if socket != _socket:
					return
			if now - _last_packet_at >= QUIET_TIMEOUT_MS:
				_retry("暂未收到成交", now)
		WebSocketPeer.STATE_CLOSING, WebSocketPeer.STATE_CLOSED:
			_retry("连接已断开", now)


func _connect(now: int) -> void:
	_socket = WebSocketPeer.new()
	_socket.inbound_buffer_size = 2 * 1024 * 1024
	_socket.max_queued_packets = 2_048
	# Godot handles protocol ping/pong frames and probes the connection while polling.
	_socket.heartbeat_interval = 30.0
	_connect_deadline = now + CONNECTION_TIMEOUT_MS
	_last_packet_at = now
	if _socket.connect_to_url(_route.url) != OK:
		_retry("无法连接", now)


func _close_socket() -> void:
	if _socket != null:
		_socket.close()
		_socket = null


func _retry(reason: String, now: int) -> void:
	_close_socket()
	is_streaming = false
	_next_attempt = now + _retry_ms
	_retry_ms = mini(_retry_ms * 2, MAX_RETRY_MS)
	_status("Binance 参考 · %s，等待重连" % reason)


func _on_packet(packet: String, received_ts: int, now: int) -> void:
	if not _active:
		return
	# JSON uses double precision, so preserve decimal trade IDs directly from the wire.
	var payload: Variant = JSON.parse_string(_wire_ids.sub(packet, '$1"$2"$3', true))
	if not payload is Dictionary:
		return
	if payload.get("e") == "serverShutdown":
		_retry("服务端将关闭当前连接", now)
		return
	var trade := _trade(payload, received_ts)
	if trade.is_empty():
		return
	_last_wire_id = trade.trade_id
	_last_packet_at = now
	_retry_ms = 1_000
	if not is_streaming:
		var route := _route
		is_streaming = true
		var stream_name := "逐笔成交" if route.market == "spot" else "永续聚合成交"
		_status("Binance 参考 · %s %s" % [route.symbol, stream_name])
		if _route != route or not is_streaming:
			return
	trade_received.emit(trade)


func _trade(row: Dictionary, received_ts: int) -> Dictionary:
	if row.get("e") != _route.event or row.get("s") != _route.symbol or not row.get("m") is bool:
		return {}
	var wire_id: Variant = row.get(_route.id_field)
	if not wire_id is String or _decimal_id.search(wire_id) == null:
		return {}
	if not _last_wire_id.is_empty() and not _id_after(wire_id, _last_wire_id):
		return {}
	var stamp := _time_ms(row.get("T"))
	if stamp == 0 or stamp - received_ts > MAX_CLOCK_SKEW_MS or received_ts - stamp > MAX_PACKET_AGE_MS:
		return {}
	var price := _positive_decimal(row.get("p"))
	var size := _positive_decimal(row.get("q"))
	if price <= 0.0 or size <= 0.0 or not is_finite(price * size):
		return {}
	return {"ts": stamp, "received_ts": received_ts, "price": price, "size": size,
		"side": -1 if row.m else 1, "provider": "binance", "symbol": _route.symbol,
		"okx_symbol": _route.okx_symbol, "market": _route.market, "source": "live", "trade_id": wire_id,
		"id": "BINANCE:%s:%s:%s" % [_route.market, _route.symbol, wire_id]}


static func _id_after(value: String, previous: String) -> bool:
	if value.length() != previous.length():
		return value.length() > previous.length()
	return value > previous


static func _time_ms(value: Variant) -> int:
	if not (value is int or value is float):
		return 0
	var stamp := float(value)
	if (not is_finite(stamp) or stamp < 1_000_000_000_000.0 or stamp > 253_402_300_799_999.0
			or floorf(stamp) != stamp):
		return 0
	return int(stamp)


static func _positive_decimal(value: Variant) -> float:
	if not value is String or not value.is_valid_float():
		return 0.0
	var number: float = value.to_float()
	return number if is_finite(number) and number > 0.0 else 0.0


static func _utc_ms() -> int:
	return roundi(Time.get_unix_time_from_system() * 1_000.0)


func _status(message: String) -> void:
	if message != _last_status:
		_last_status = message
		status_changed.emit(message)
