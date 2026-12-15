extends SceneTree

const OKXFeed := preload("res://data/okx_feed.gd")
const DEFAULT_SYMBOLS := ["NVDA-USDT-SWAP", "ETH-USDT"]

var _symbols: Array[String] = []
var _feeds: Array[Node] = []
var _files: Dictionary = {}
var _counts: Dictionary = {}


func _initialize() -> void:
	call_deferred("_run")


func _run() -> void:
	var output := "user://pilot_inputs"
	var duration := 60
	for argument: String in OS.get_cmdline_user_args():
		if argument.begins_with("--out="):
			output = argument.trim_prefix("--out=")
		elif argument.begins_with("--seconds="):
			duration = argument.trim_prefix("--seconds=").to_int()
		elif argument.begins_with("--symbol="):
			var symbol := argument.trim_prefix("--symbol=").to_upper()
			if OKXFeed.instrument_type(symbol).is_empty() or _symbols.has(symbol):
				printerr("Invalid or repeated OKX instrument: ", symbol)
				quit(1)
				return
			_symbols.append(symbol)
	if _symbols.is_empty():
		_symbols.assign(DEFAULT_SYMBOLS)
	if duration < 1 or _symbols.size() > 4 or DirAccess.make_dir_recursive_absolute(output) != OK:
		printerr("Expected a writable output directory, positive duration, and up to four instruments")
		quit(1)
		return
	var started := _utc_ms()
	for symbol: String in _symbols:
		if not _start_feed(symbol, output, started):
			_finish(1)
			return
	await create_timer(duration).timeout
	_finish(0)


func _start_feed(symbol: String, output: String, started: int) -> bool:
	var path := output.path_join("%s-%d-%d.jsonl" % [symbol, started, OS.get_process_id()])
	var file := FileAccess.open(path, FileAccess.WRITE)
	if file == null:
		printerr("Could not open ", path)
		return false
	_files[symbol] = file
	_counts[symbol] = {"quote": 0, "trade": 0}
	var feed := OKXFeed.new()
	_feeds.append(feed)
	root.add_child(feed)
	feed.quote_received.connect(_record.bind(symbol, "quote"))
	feed.trade_received.connect(_record.bind(symbol, "trade"))
	feed.status_changed.connect(_status.bind(symbol))
	feed.start(symbol, false, false)
	return true


func _record(record: Dictionary, symbol: String, kind: String) -> void:
	if record.get("source") != "live":
		return
	_counts[symbol][kind] += 1
	_files[symbol].store_line(JSON.stringify({"kind": kind, "symbol": symbol, "data": record}))


func _status(message: String, symbol: String) -> void:
	_files[symbol].store_line(JSON.stringify({"kind": "status", "symbol": symbol, "received_ts": _utc_ms(), "message": message}))


func _finish(exit_code: int) -> void:
	for feed: Node in _feeds:
		feed.stop()
	for symbol: String in _files:
		var file: FileAccess = _files[symbol]
		file.flush()
		if file.get_error() != OK or _counts[symbol].quote == 0:
			exit_code = 1
		print(symbol, " quotes=", _counts[symbol].quote, " trades=", _counts[symbol].trade, " ", file.get_path_absolute())
		file.close()
	quit(exit_code)


static func _utc_ms() -> int:
	return int(Time.get_unix_time_from_system() * 1000.0)
