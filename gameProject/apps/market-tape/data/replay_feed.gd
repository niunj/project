extends Node

signal trade_received(trade: Dictionary)
signal quote_received(quote: Dictionary)
signal status_changed(message: String)
signal history_completed(info: Dictionary)
signal playback_finished

enum Stage { IDLE, LOADING, HISTORY, PLAYING, DONE }

const REQUIRED_COLUMNS := ["ts", "price", "size", "side", "id"]
const LOAD_BATCH := 1800
const EMIT_BATCH := 1400
const MAX_REAL_GAP_MS := 2_000.0

var _stage: Stage = Stage.IDLE
var _file: FileAccess
var _columns: Dictionary = {}
var _column_count := 0
var _symbol := "CSV"
var _trades: Array[Dictionary] = []
var _ids: Dictionary = {}
var _has_out_of_order_rows := false
var _record_number := 1
var _history_count := 0
var _play_index := 0
var _speed := 1.0
var _paused := false
var _scheduled_delay := 0.0
var _remaining_delay := 0.0


func start(path: String, speed: float = 1.0) -> void:
	stop()
	set_speed(speed)
	_symbol = path.get_file().get_basename().to_upper()
	if _symbol.is_empty():
		_symbol = "CSV"
	_file = FileAccess.open(path, FileAccess.READ)
	if _file == null:
		_fail("无法打开 CSV（%s）" % error_string(FileAccess.get_open_error()))
		return
	if not _read_header():
		return
	_stage = Stage.LOADING
	set_process(true)
	status_changed.emit("正在读取 CSV 逐笔历史")


func stop() -> void:
	_stage = Stage.IDLE
	if _file != null:
		_file.close()
		_file = null
	_columns.clear()
	_trades.clear()
	_ids.clear()
	_has_out_of_order_rows = false
	_record_number = 1
	_history_count = 0
	_play_index = 0
	_paused = false
	_scheduled_delay = 0.0
	_remaining_delay = 0.0
	set_process(false)


func set_speed(speed: float) -> void:
	if not is_finite(speed):
		return
	_speed = clampf(speed, 0.1, 1000.0)
	if _stage == Stage.PLAYING and _scheduled_delay > 0.0:
		var remaining_fraction := clampf(_remaining_delay / _scheduled_delay, 0.0, 1.0)
		_scheduled_delay = _delay_to_next_trade()
		_remaining_delay = _scheduled_delay * remaining_fraction
	if _stage == Stage.PLAYING:
		_update_playback_status()


func set_paused(paused: bool) -> void:
	_paused = paused
	if _stage == Stage.PLAYING:
		_update_playback_status()


func is_paused() -> bool:
	return _paused


func _process(delta: float) -> void:
	match _stage:
		Stage.LOADING:
			_read_chunk()
		Stage.HISTORY:
			_emit_history()
		Stage.PLAYING:
			if not _paused:
				_advance_replay(delta)


func _read_header() -> bool:
	var fields := _file.get_csv_line()
	_column_count = fields.size()
	for index in range(fields.size()):
		var field := fields[index].trim_prefix("\ufeff").strip_edges().to_lower()
		if field.is_empty() or _columns.has(field):
			_fail("CSV 表头包含空列名或重复列名")
			return false
		_columns[field] = index
	for field in REQUIRED_COLUMNS:
		if not _columns.has(field):
			_fail("CSV 缺少 %s 列，需要 ts,price,size,side,id" % field)
			return false
	return true


func _read_chunk() -> void:
	for _row in range(LOAD_BATCH):
		if _file.get_position() >= _file.get_length():
			_finish_load()
			return
		var fields := _file.get_csv_line()
		_record_number += 1
		if fields.size() == 1 and fields[0].strip_edges().is_empty():
			continue
		if fields.size() != _column_count:
			_fail("CSV 第 %d 条记录的列数与表头不符" % _record_number)
			return
		var trade := _parse_trade(fields)
		if trade.is_empty():
			_fail("CSV 第 %d 条记录无效，请检查时间、价格、数量、方向和 ID" % _record_number)
			return
		var id: String = trade.id
		if _ids.has(id):
			if _trades[int(_ids[id])] != trade:
				_fail("CSV 第 %d 条记录的成交 ID 与较早记录冲突" % _record_number)
				return
			continue
		if not _trades.is_empty() and int(trade.ts) < int(_trades.back().ts):
			_has_out_of_order_rows = true
		_ids[id] = _trades.size()
		_trades.append(trade)


func _parse_trade(fields: PackedStringArray) -> Dictionary:
	var time_text := fields[int(_columns.ts)].strip_edges()
	var price_text := fields[int(_columns.price)].strip_edges()
	var size_text := fields[int(_columns.size)].strip_edges()
	var side_text := fields[int(_columns.side)].strip_edges().to_lower()
	var id := fields[int(_columns.id)].strip_edges()
	if not time_text.is_valid_int() or not price_text.is_valid_float() or not size_text.is_valid_float() or id.is_empty():
		return {}
	var ts := time_text.to_int()
	var price := price_text.to_float()
	var trade_size := size_text.to_float()
	if ts <= 0 or ts > 253_402_300_799_999 or not is_finite(price) or not is_finite(trade_size) or price <= 0.0 or trade_size <= 0.0:
		return {}
	var side := 0
	match side_text:
		"1", "+1", "buy":
			side = 1
		"-1", "sell":
			side = -1
		"0", "unknown":
			pass
		_:
			return {}
	return {"ts": ts, "price": price, "size": trade_size, "side": side, "id": id}


func _finish_load() -> void:
	_file.close()
	_file = null
	if _trades.is_empty():
		_fail("CSV 中没有逐笔成交记录")
		return
	if _has_out_of_order_rows:
		_trades.sort_custom(func(a: Dictionary, b: Dictionary) -> bool:
			if a.ts == b.ts:
				return int(_ids[a.id]) < int(_ids[b.id])
			return int(a.ts) < int(b.ts)
		)
	_ids.clear()
	_history_count = maxi(1, int(floor(float(_trades.size()) * 0.7)))
	_stage = Stage.HISTORY


func _emit_history() -> void:
	var end := mini(_play_index + EMIT_BATCH, _history_count)
	while _play_index < end:
		var trade := _trades[_play_index]
		_play_index += 1
		trade_received.emit(trade)
		if _stage != Stage.HISTORY:
			return
	if _play_index < _history_count:
		return
	history_completed.emit({
		"symbol": _symbol, "source": "replay", "succeeded": true, "complete": true,
		"history_count": _history_count, "first_ts": _trades.front().ts,
		"last_ts": _trades[_history_count - 1].ts, "total_count": _trades.size(),
	})
	if _stage != Stage.HISTORY:
		return
	if _play_index >= _trades.size():
		_finish_replay()
		return
	_stage = Stage.PLAYING
	_scheduled_delay = _delay_to_next_trade()
	_remaining_delay = _scheduled_delay
	_update_playback_status()


func _advance_replay(delta: float) -> void:
	_remaining_delay -= delta * 1000.0
	for _tick in range(EMIT_BATCH):
		if _paused or _remaining_delay > 0.0:
			return
		var trade := _trades[_play_index]
		_play_index += 1
		trade_received.emit(trade)
		if _stage != Stage.PLAYING:
			return
		if _play_index >= _trades.size():
			_finish_replay()
			return
		_scheduled_delay = _delay_to_next_trade()
		_remaining_delay += _scheduled_delay


func _delay_to_next_trade() -> float:
	if _play_index <= 0 or _play_index >= _trades.size():
		return 0.0
	var gap := int(_trades[_play_index].ts) - int(_trades[_play_index - 1].ts)
	return minf(float(gap) / _speed, MAX_REAL_GAP_MS)


func _update_playback_status() -> void:
	if _paused:
		status_changed.emit("CSV 回放已暂停")
	else:
		status_changed.emit("CSV 回放 · %s×" % String.num(_speed, 2))


func _finish_replay() -> void:
	var count := _trades.size()
	stop()
	_stage = Stage.DONE
	status_changed.emit("CSV 回放结束 · 共 %d 笔" % count)
	playback_finished.emit()


func _fail(message: String) -> void:
	stop()
	status_changed.emit(message)
	history_completed.emit({
		"symbol": _symbol, "source": "replay", "succeeded": false, "complete": false,
		"history_count": 0, "error": message,
	})
