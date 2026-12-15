extends Node

signal trade_received(trade: Dictionary)
signal quote_received(quote: Dictionary)
signal status_changed(message: String)
signal history_completed(info: Dictionary)

const SESSION_DATES := ["2026-11-19", "2026-11-20", "2026-11-23", "2026-11-24"]
const SESSION_LEVELS := [
	[[0, 182.10], [42, 183.00], [108, 181.70], [190, 183.10], [248, 182.40], [390, 184.20]],
	[[0, 184.65], [37, 185.45], [85, 184.25], [170, 185.10], [255, 183.85], [390, 184.70]],
	[[0, 184.15], [50, 183.45], [118, 184.90], [190, 184.30], [272, 186.15], [390, 185.25]],
	[[0, 185.40], [38, 184.80], [76, 185.50], [100, 185.75], [107, 186.25],
		[111, 186.35], [116, 185.85], [120, 185.15], [125, 185.43], [129, 185.68],
		[131, 186.00], [133, 186.16], [135, 186.48], [137, 186.63], [145, 186.30],
		[197, 185.85], [295, 186.75], [390, 186.12]],
]
const MINUTE_MS := 60_000
const LIVE_START_MINUTE := 135
const HISTORY_BATCH := 650

var _random := RandomNumberGenerator.new()
var _symbol := "DEMO"
var _active := false
var _backfilling := false
var _session_index := 0
var _session_start := 0
var _history_end := 0
var _next_tick := 0
var _simulated_time := 0.0
var _trade_count := 0
var _first_tick := 0
var _guide_segment := 0
var _midpoint := 0.0
var _previous_tick := 0


func start(symbol: String = "DEMO") -> void:
	stop()
	_symbol = symbol.strip_edges().to_upper()
	if _symbol.is_empty():
		_symbol = "DEMO"
	_random.seed = 0x6D61726B
	_trade_count = 0
	_active = true
	_backfilling = true
	_select_session(0)
	_first_tick = _session_start
	set_process(true)
	status_changed.emit("正在生成模拟逐笔历史")


func stop() -> void:
	_active = false
	_backfilling = false
	set_process(false)


func _process(delta: float) -> void:
	if not _active:
		return
	if _backfilling:
		_fill_history()
		return
	_simulated_time += delta * 1000.0
	for _tick in range(64):
		if not _active or float(_next_tick) > _simulated_time:
			return
		_emit_tick(_next_tick, true)
		if _next_tick >= _session_start + 390 * MINUTE_MS:
			stop()
			status_changed.emit("模拟交易时段结束")
			return
		_next_tick = mini(_next_tick + _interval(_next_tick), _session_start + 390 * MINUTE_MS)


func _fill_history() -> void:
	for _tick in range(HISTORY_BATCH):
		var include_quote := _session_index == SESSION_DATES.size() - 1 and _trade_count % 4 == 0
		_emit_tick(_next_tick, include_quote or _next_tick == _history_end)
		if not _active:
			return
		if _next_tick < _history_end:
			_next_tick = mini(_next_tick + _interval(_next_tick), _history_end)
			continue
		if _session_index < SESSION_DATES.size() - 1:
			_select_session(_session_index + 1)
			continue
		_backfilling = false
		_simulated_time = float(_next_tick)
		_next_tick += _interval(_next_tick)
		history_completed.emit({
			"symbol": _symbol, "source": "demo", "succeeded": true, "complete": true,
			"history_count": _trade_count, "first_ts": _first_tick, "last_ts": _history_end,
		})
		if _active:
			status_changed.emit("模拟实时 · 合成成交与报价")
		return


func _select_session(index: int) -> void:
	_session_index = index
	var date: String = SESSION_DATES[index]
	_session_start = int(Time.get_unix_time_from_datetime_string(date + "T14:30:00")) * 1000
	var end_minute := LIVE_START_MINUTE if index == SESSION_DATES.size() - 1 else 390
	_history_end = _session_start + end_minute * MINUTE_MS
	_next_tick = _session_start
	_previous_tick = _session_start
	_guide_segment = 0
	_midpoint = float(SESSION_LEVELS[index][0][1])


func _interval(ts: int) -> int:
	if _session_index < SESSION_DATES.size() - 1:
		return _random.randi_range(3_500, 17_000)
	if ts < _session_start + (LIVE_START_MINUTE - 30) * MINUTE_MS:
		return _random.randi_range(900, 10_800)
	return _random.randi_range(260, 2_500)


func _emit_tick(ts: int, include_quote: bool) -> void:
	var minute := float(ts - _session_start) / MINUTE_MS
	var levels: Array = SESSION_LEVELS[_session_index]
	while _guide_segment + 2 < levels.size() and minute > float(levels[_guide_segment + 1][0]):
		_guide_segment += 1
	var left: Array = levels[_guide_segment]
	var right: Array = levels[_guide_segment + 1]
	var span := float(right[0]) - float(left[0])
	var slope := (float(right[1]) - float(left[1])) / span
	var guide := float(left[1]) + (minute - float(left[0])) * slope
	guide += 0.065 * sin(minute * 2.55) + 0.035 * sin(minute * 6.20 + float(_session_index))
	var elapsed := maxf(0.16, float(ts - _previous_tick) / 1000.0)
	var noise := _random.randfn(0.0, 0.012 * sqrt(elapsed))
	_midpoint += (guide - _midpoint) * (1.0 - exp(-elapsed / 15.0)) + noise
	_previous_tick = ts

	var pressure := clampf(slope * 3.7 + 0.26 * sin(minute * 2.55) + (guide - _midpoint) * 2.3, -0.78, 0.78)
	var direction := _random.randf()
	var side := 0
	if direction >= 0.08:
		side = 1 if direction < 0.54 + pressure * 0.5 else -1
	var half_spread := 0.02 if _random.randf() < 0.16 + absf(pressure) * 0.24 else 0.01
	var bid := snappedf(_midpoint - half_spread, 0.01)
	var ask := snappedf(_midpoint + half_spread, 0.01)
	var price := snappedf(_midpoint, 0.01)
	if side != 0:
		price = ask if side == 1 else bid
	var size_scale := 0.8 + absf(pressure) * 1.9
	var shares := maxf(5.0, roundf(exp(_random.randfn(4.65, 0.82)) * size_scale / 5.0) * 5.0)
	if _random.randf() < 0.018:
		shares *= _random.randi_range(4, 15)
	_trade_count += 1
	if include_quote:
		quote_received.emit({
			"ts": ts, "bid": bid, "ask": ask,
			"bid_size": float(_random.randi_range(100, 1400)) * (1.0 + 0.4 * pressure),
			"ask_size": float(_random.randi_range(100, 1400)) * (1.0 - 0.4 * pressure),
		})
	if _active:
		trade_received.emit({
			"ts": ts, "price": price, "size": shares, "side": side,
			"id": "%s:%d" % [_symbol, _trade_count],
		})
