extends RefCounted

const LiveMarketWindow := preload("res://data/live_market_window.gd")

const SYMBOL := "NVDA-USDT-SWAP"
const PROFILE_PATH := "res://data/nvda_trading_pilot.json"
const LEDGER_PATH := "user://nvda_paper_ledger.jsonl"
const HORIZON_MS := 900_000
const DAY_MS := 86_400_000
const FEATURES := ["ret_60s_bp", "ret_300s_bp", "ret_900s_bp", "bbo_imbalance", "spread_bp", "flow_300s"]

var _profile: Dictionary
var _ledger_path: String
var _window := LiveMarketWindow.new()
var _last_clock := 0
var _last_decision := -1
var _position: Dictionary = {}
var _last_result: Dictionary = {}
var _settled_count := 0
var _net_total_bp := 0.0
var _blocked_until := 0
var _ledger_error := false


func _init(profile: Dictionary = {}, ledger_path: String = LEDGER_PATH) -> void:
	_ledger_path = ledger_path
	var supplied: Variant = profile if not profile.is_empty() else _load_profile()
	_profile = supplied if supplied is Dictionary and _valid_profile(supplied) else {}
	_restore_results()


func note_quote(symbol: String, quote: Dictionary) -> void:
	if symbol == SYMBOL and not _window.note_quote(quote, _max_age()):
		suspend("本地时钟跳变")


func note_trade(symbol: String, trade: Dictionary) -> void:
	if symbol == SYMBOL:
		_window.note_trade(trade, _max_age())


func update(now_ms: int, context: Dictionary) -> Dictionary:
	if context.get("symbol", "") != SYMBOL:
		return _status("collecting", "等待 NVDA 永续逐笔与盘口")
	if not context.get("live", false) or (_last_clock > 0 and now_ms < _last_clock):
		suspend("实时盘口不可用")
		return _status("stale", "实时盘口中断，暂停纸面试单")
	_last_clock = now_ms
	_window.set_trade_stream(now_ms, bool(context.get("trades_online", false)))
	if _profile.is_empty():
		return _status("collecting", "等待通过格式校验的历史模型")
	if _ledger_error:
		return _status("stale", "无法保存试单账本，已暂停")
	if now_ms < _blocked_until:
		return _status("no_trade", "有未核实的试单平仓，暂停至下个 UTC 日")
	if not _position.is_empty():
		_advance_position(now_ms)
		if _position.is_empty():
			return _last_result
		if _book_at(now_ms).is_empty():
			return _status("stale", "实时盘口过期，等候纸面试单结果")
		return _status("candidate", "纸面持仓中" if _position.has("entry_px") else "等待模拟进场")
	if not context.get("allow_entries", true):
		return _status("no_trade", "当前未选中 15 分钟纸面试单")
	var cadence := int(_profile.decision_ms)
	var origin := now_ms - posmod(now_ms, cadence)
	if origin == _last_decision:
		return _last_result
	if now_ms - origin > _max_age():
		return _status("collecting", "等待下一次纸面观察时点") if _last_result.is_empty() else _last_result
	_last_decision = origin
	var origin_book := _book_at(origin)
	if origin_book.is_empty():
		return _remember("stale", "观察时点缺少新鲜的双边报价")
	if float(_profile.weights.get("flow_300s", 0.0)) != 0.0 \
			and (_window.trade_stream_since == 0 or origin - _window.trade_stream_since < 300_000):
		return _remember("collecting", "等待连续 5 分钟的实时成交订阅")
	var features := _features(origin, origin_book)
	if features.is_empty():
		return _remember("collecting", "正在积累约 15 分钟实时盘口")
	var score := _forecast(features)
	var cost := float(features.spread_bp) + 2.0 * float(_profile.fee_bp)
	var net_edge := absf(score) - cost
	var detail := {"direction": "up" if score > 0.0 else "down", "origin_ts": origin,
		"expiry_ts": origin + HORIZON_MS, "gross_edge_bp": absf(score), "cost_bp": cost,
		"net_edge_bp": net_edge, "score_bp": score, "features": features}
	if absf(score) <= 0.00001 or net_edge < float(_profile.min_net_bp):
		return _remember("no_trade", "预估波动未通过扣费门槛", detail)
	if float(features.spread_bp) > float(_profile.max_spread_bp):
		return _remember("no_trade", "盘口价差超过试单范围", detail)
	var entry_due := origin + int(_profile.entry_latency_ms)
	var exit_due := origin + HORIZON_MS + int(_profile.exit_latency_ms)
	if entry_due <= now_ms:
		return _remember("no_trade", "已超过纸面进场时点", detail)
	if bool(_profile.get("guard_funding_hour", true)) and _crosses_hour(entry_due, exit_due):
		return _remember("no_trade", "纸面持仓跨整点，等待下一观察时点", detail)
	_position = detail
	_position["entry_due"] = entry_due
	_position["exit_due"] = exit_due
	_position["expiry_ts"] = exit_due
	_position["id"] = "%d-%d-%d" % [OS.get_process_id(), origin, Time.get_ticks_usec()]
	if not _write_event("signal", _position, now_ms):
		_position.clear()
		return _remember("stale", "无法保存试单账本，已暂停")
	return _status("candidate", "等待模拟进场")


func suspend(reason: String = "行情页已关闭") -> void:
	if not _position.is_empty():
		_finish_unavailable(reason, _utc_ms())
	_window.clear()
	_last_clock = 0
	_last_decision = -1
	_last_result = {}


func has_pending_trial() -> bool:
	return not _position.is_empty()


func _advance_position(now_ms: int) -> void:
	var up: bool = _position.direction == "up"
	var quantity := float(_profile.quantity)
	if not _position.has("entry_px"):
		if now_ms < int(_position.entry_due):
			return
		var entry := _book_at(int(_position.entry_due))
		if entry.is_empty() or float(entry.ask_size if up else entry.bid_size) < quantity:
			_finish_unavailable("进场时无足量、新鲜盘口", now_ms)
			return
		_position["entry_px"] = float(entry.ask if up else entry.bid)
		_position["entry_quote_ts"] = entry.ts
		if not _write_event("entry", _position, now_ms):
			_position = {}
			_remember("stale", "纸面进场未能写入账本，试单已暂停")
			return
	if now_ms < int(_position.exit_due):
		return
	var exit := _book_at(int(_position.exit_due))
	if exit.is_empty() or float(exit.bid_size if up else exit.ask_size) < quantity:
		_finish_unavailable("平仓时无足量、新鲜盘口", now_ms)
		return
	var entry_px := float(_position.entry_px)
	var exit_px := float(exit.bid if up else exit.ask)
	var fee := quantity * (entry_px + exit_px) * float(_profile.fee_bp) / 10_000.0
	var gross := quantity * (exit_px - entry_px) * (1 if up else -1)
	var net := gross - fee
	var result := _position.duplicate()
	result.merge({"exit_px": exit_px, "exit_quote_ts": exit.ts, "quantity": quantity, "fee_usdt": fee,
		"net_usdt": net, "realized_net_bp": 10_000.0 * net / (entry_px * quantity)})
	if not _write_event("settled", result, now_ms):
		_blocked_until = _next_day(int(_position.entry_due))
		_position = {}
		_remember("stale", "纸面平仓未能写入账本，试单已暂停")
		return
	_settled_count += 1
	_net_total_bp += float(result.realized_net_bp)
	_position = {}
	_remember("expired", "纸面结算 %+.2f USDT" % net, result)


func _finish_unavailable(reason: String, now_ms: int) -> void:
	var result := _position.duplicate()
	result["reason"] = reason
	var has_entry := _position.has("entry_px")
	if has_entry:
		_blocked_until = _next_day(int(_position.entry_due))
	var saved := _write_event("missing_exit" if has_entry else "no_fill", result, now_ms)
	_position = {}
	if saved:
		_remember("expired", reason, result)
	else:
		_remember("stale", "试单结果无法写入账本，已暂停")


func _features(origin: int, book: Dictionary) -> Dictionary:
	var result := _window.features(origin, book, _max_age(), [60, 300, 900], [300])
	result.erase("depth_log")
	return result


func _forecast(features: Dictionary) -> float:
	var score := float(_profile.intercept_bp)
	for name: String in _profile.weights:
		score += float(_profile.weights[name]) * float(features[name])
	return score


func _book_at(at_ms: int) -> Dictionary:
	return _window.book_at(at_ms, _max_age())


func _status(state: String, reason: String, detail: Dictionary = {}) -> Dictionary:
	var result := (_position if detail.is_empty() else detail).duplicate()
	result.merge({"state": state, "reason": reason, "paper_only": true, "settled_count": _settled_count,
		"mean_net_bp": _net_total_bp / _settled_count if _settled_count > 0 else 0.0,
		"validation_status": _profile.get("validation_status", "sampling"),
		"validation_count": int(_profile.get("validation_count", 0)),
		"validation_net_bp": float(_profile.get("validation_net_bp", 0.0))}, true)
	return result


func _remember(state: String, reason: String, detail: Dictionary = {}) -> Dictionary:
	_last_result = _status(state, reason, detail)
	return _last_result


func _restore_results() -> void:
	if _ledger_path.is_empty() or not FileAccess.file_exists(_ledger_path):
		return
	var file := FileAccess.open(_ledger_path, FileAccess.READ)
	if file == null:
		_ledger_error = true
		return
	var open_entries := {}
	while file.get_position() < file.get_length():
		var item: Variant = JSON.parse_string(file.get_line())
		if not item is Dictionary or item.get("model") != _profile.get("version") or not item.has("id"):
			continue
		match item.get("event"):
			"entry":
				open_entries[item.id] = int(item.get("entry_due", 0))
			"settled":
				open_entries.erase(item.id)
				if _number(item.get("realized_net_bp")):
					_settled_count += 1
					_net_total_bp += float(item.realized_net_bp)
			"missing_exit":
				open_entries.erase(item.id)
				_blocked_until = maxi(_blocked_until, _next_day(int(item.get("entry_due", 0))))
	for timestamp: int in open_entries.values():
		_blocked_until = maxi(_blocked_until, _next_day(timestamp))


func _write_event(event: String, details: Dictionary, now_ms: int) -> bool:
	if _ledger_path.is_empty():
		return true
	var mode := FileAccess.READ_WRITE if FileAccess.file_exists(_ledger_path) else FileAccess.WRITE_READ
	var file := FileAccess.open(_ledger_path, mode)
	if file == null:
		_ledger_error = true
		return false
	file.seek_end()
	var row := details.duplicate()
	row.merge({"event": event, "logged_at": now_ms, "symbol": SYMBOL, "model": _profile.get("version", ""),
		"fee_bp_each": _profile.get("fee_bp"), "quantity": _profile.get("quantity"), "paper_only": true}, true)
	file.store_line(JSON.stringify(row))
	file.flush()
	_ledger_error = file.get_error() != OK
	return not _ledger_error


func _max_age() -> int:
	return int(_profile.get("max_quote_age_ms", 2_000))


static func _number(value: Variant) -> bool:
	return (value is int or value is float) and is_finite(float(value))


static func _valid_profile(profile: Dictionary) -> bool:
	if int(profile.get("schema", 0)) != 1 or profile.get("symbol") != SYMBOL or int(profile.get("horizon_ms", 0)) != HORIZON_MS \
			or not profile.get("weights") is Dictionary or str(profile.get("version", "")).is_empty():
		return false
	for name: String in ["intercept_bp", "fee_bp", "quantity", "min_net_bp", "max_spread_bp", "decision_ms",
			"entry_latency_ms", "exit_latency_ms", "max_quote_age_ms"]:
		if not _number(profile.get(name)) or (name != "intercept_bp" and float(profile[name]) < 0.0):
			return false
	if profile.weights.is_empty() or profile.quantity <= 0.0 or profile.decision_ms < 1_000 \
			or posmod(int(profile.decision_ms), 1_000) != 0 or profile.max_quote_age_ms <= 0 \
			or profile.entry_latency_ms < 1_000 or profile.exit_latency_ms < 0 \
			or posmod(int(profile.entry_latency_ms), 1_000) != 0 or posmod(int(profile.exit_latency_ms), 1_000) != 0:
		return false
	for name: Variant in profile.weights:
		if name not in FEATURES or not _number(profile.weights[name]):
			return false
	return true


static func _load_profile() -> Variant:
	return JSON.parse_string(FileAccess.get_file_as_string(PROFILE_PATH)) if FileAccess.file_exists(PROFILE_PATH) else {}


static func _crosses_hour(first: int, last: int) -> bool:
	return last - first >= 3_600_000 - posmod(first, 3_600_000)


static func _next_day(timestamp: int) -> int:
	return timestamp - posmod(timestamp, DAY_MS) + DAY_MS


static func _utc_ms() -> int:
	return int(Time.get_unix_time_from_system() * 1000.0)
