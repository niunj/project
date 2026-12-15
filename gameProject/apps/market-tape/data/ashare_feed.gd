extends Node

signal trade_received(trade: Dictionary)
signal quote_received(quote: Dictionary)
signal status_changed(message: String)
signal history_completed(info: Dictionary)

const BRIDGE := "res://data/futu_bridge.py"
const WATCHDOG_MS := 24_000
const READ_SIZE := 16_384
const MAX_READS := 8
const CODE := "^(?:(SH|SZ)\\.([0-9]{6})|([0-9]{6})\\.(SH|SZ))$"

var is_streaming := false
var feed_name := "富途 OpenD"

var _code := ""
var _program := ""
var _port := 11111
var _script := ""
var _pid := 0
var _stdio: FileAccess
var _stderr: FileAccess
var _buffer := PackedByteArray()
var _active := false
var _next_start := 0
var _backoff := 1_000
var _deadline := 0
var _initial_history := true
var _latest_trade_ts := 0
var _before_reconnect := 0
var _book_enabled := false
var _quotes_only := false


func start(symbol: String, quotes_only: bool = false) -> void:
	stop()
	_quotes_only = quotes_only
	_code = canonical_symbol(symbol)
	if _code.is_empty():
		_fail_start("A 股代码请使用 600519.SH 或 000001.SZ")
		return
	_script = FileAccess.get_file_as_string(BRIDGE)
	if _script.is_empty():
		_fail_start("无法读取 OpenD 行情桥")
		return
	_program = OS.get_environment("MARKET_TAPE_PYTHON").strip_edges()
	if _program.is_empty():
		_program = "python" if OS.get_name() == "Windows" else "python3"
	var port_text := OS.get_environment("MARKET_TAPE_FUTU_PORT").strip_edges()
	_port = 11111 if port_text.is_empty() else port_text.to_int()
	if not port_text.is_empty() and (not port_text.is_valid_int() or _port < 1 or _port > 65_535):
		_fail_start("OpenD 端口配置无效")
		return
	_active = true
	set_process(true)
	_launch()


static func canonical_symbol(symbol: String) -> String:
	var matched := RegEx.create_from_string(CODE).search(symbol.strip_edges().to_upper())
	if matched == null:
		return ""
	var market := matched.get_string(1)
	if market.is_empty():
		return matched.get_string(4) + "." + matched.get_string(3)
	return market + "." + matched.get_string(2)


func stop() -> void:
	_active = false
	is_streaming = false
	_initial_history = true
	_latest_trade_ts = 0
	_before_reconnect = 0
	_next_start = 0
	_backoff = 1_000
	_book_enabled = false
	set_process(false)
	_close_bridge()


func _exit_tree() -> void:
	stop()


func _process(_delta: float) -> void:
	if not _active:
		return
	var clock := Time.get_ticks_msec()
	if _pid == 0:
		if clock >= _next_start:
			_launch()
		return
	_read_bridge()
	if _pid == 0:
		return
	if not OS.is_process_running(_pid):
		# Drain once more for a child which wrote its final error just before exiting.
		_read_bridge()
		if _pid > 0:
			_disconnect("OpenD 行情桥已退出", true)
	elif clock >= _deadline:
		_disconnect("OpenD 行情响应超时", true)


func _launch() -> void:
	status_changed.emit("正在连接本机富途 OpenD")
	var arguments := PackedStringArray(["-u", "-c", _script, _code, str(_port)])
	if _quotes_only:
		arguments.append("--quotes-only")
	var pipes := OS.execute_with_pipe(
		_program, arguments, false
	)
	if pipes.is_empty():
		_fail_start("无法启动 Python，请安装 Python 或设置 MARKET_TAPE_PYTHON")
		return
	_stdio = pipes.stdio
	_stderr = pipes.stderr
	_pid = pipes.pid
	_deadline = Time.get_ticks_msec() + WATCHDOG_MS


func _close_bridge() -> void:
	if _pid > 0 and OS.is_process_running(_pid):
		OS.kill(_pid)
	_pid = 0
	_stdio = null
	_stderr = null
	_buffer.clear()


func _read_bridge() -> void:
	for _i in MAX_READS:
		var block := _stdio.get_buffer(READ_SIZE)
		if block.is_empty():
			break
		_buffer.append_array(block)
	for _i in MAX_READS:
		# Drain stderr so arbitrary SDK log output can never block the bridge.
		if _stderr.get_buffer(READ_SIZE).is_empty():
			break
	var start_index := 0
	while true:
		var end_index := _buffer.find(10, start_index)
		if end_index < 0:
			break
		var value: Variant = JSON.parse_string(_buffer.slice(start_index, end_index).get_string_from_utf8())
		start_index = end_index + 1
		if value is Dictionary:
			_on_event(value)
			if _pid == 0:
				return
	if start_index > 0:
		_buffer = _buffer.slice(start_index)
	elif _buffer.size() > 512 * 1024:
		_disconnect("OpenD 行情桥输出格式无效", true)


func _on_event(message: Dictionary) -> void:
	_deadline = Time.get_ticks_msec() + WATCHDOG_MS
	match message.get("event", ""):
		"ready":
			is_streaming = true
			_backoff = 1_000
			_book_enabled = message.get("book", false)
			var details := "逐笔与盘口已订阅" if _book_enabled else "逐笔已订阅，盘口不可用"
			if _quotes_only:
				details = "买一卖一已订阅"
			status_changed.emit("富途 OpenD · " + details)
		"trades":
			for trade: Dictionary in message.get("data", []):
				var timestamp := int(trade.ts)
				_latest_trade_ts = maxi(_latest_trade_ts, timestamp)
				trade_received.emit(trade)
		"quote":
			quote_received.emit(message.data)
		"history":
			_on_history(message)
		"error":
			_disconnect(str(message.get("message", "OpenD 行情桥异常")), message.get("retry", true))


func _on_history(message: Dictionary) -> void:
	var count := int(message.get("count", 0))
	var oldest := int(message.get("oldest_ms", 0))
	var gap_possible := _before_reconnect > 0 and (oldest == 0 or oldest > _before_reconnect)
	var capped: bool = message.get("truncated", false)
	var success: bool = message.get("ok", false)
	var incomplete := capped if _initial_history else gap_possible
	_history_result(success, count, incomplete, str(message.get("error", "")), oldest)
	if success:
		var depth := "最多 1000 笔" if capped else "OpenD 最近可用"
		var quote_state := "" if _book_enabled else " · 盘口不可用"
		status_changed.emit("富途 OpenD · 已回补 %d 笔（%s）%s" % [count, depth, quote_state])
	else:
		status_changed.emit("富途 OpenD · 历史回补失败，继续接收逐笔推送")


func _history_result(ok: bool, count: int, truncated: bool, reason: String, oldest: int = 0) -> void:
	history_completed.emit({
		"ok": ok, "initial": _initial_history, "truncated": truncated,
		"count": count, "oldest_ms": oldest, "error": reason,
	})
	if ok:
		_initial_history = false


func _fail_start(message: String) -> void:
	_active = false
	set_process(false)
	status_changed.emit(message)
	_history_result(false, 0, false, message)


func _disconnect(message: String, retry: bool) -> void:
	is_streaming = false
	_close_bridge()
	if not retry:
		_fail_start(message)
		return
	_before_reconnect = _latest_trade_ts
	if _initial_history:
		_history_result(false, 0, false, message)
	status_changed.emit(message + "，等待重连")
	_next_start = Time.get_ticks_msec() + _backoff
	_backoff = mini(_backoff * 2, 30_000)
