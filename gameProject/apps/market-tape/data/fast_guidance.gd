extends RefCounted

const LiveMarketWindow := preload("res://data/live_market_window.gd")
const OKXFeed := preload("res://data/okx_feed.gd")
const PROFILE_PATH := "res://data/okx_fast_guidance.json"
const MAX_QUOTE_AGE_MS := 2_000
const SCORE_EPSILON := 0.00001
const RETURNS_SECONDS: Array[int] = [30, 60, 300, 900]
const FLOW_SECONDS: Array[int] = [60, 300]
const FEATURES := ["ret_30s_bp", "ret_60s_bp", "ret_300s_bp", "ret_900s_bp", "bbo_imbalance",
	"spread_bp", "depth_log", "flow_60s", "flow_300s"]

var _symbol := ""
var _profiles: Dictionary = {}
var _window := LiveMarketWindow.new()
var _results: Dictionary = {}
var _last_clock := 0
var _candidate: Dictionary = {}
var _available_from := 0


func _init(definition: Dictionary = {}) -> void:
	var loaded: Variant = definition if not definition.is_empty() else _read_profile()
	if not loaded is Dictionary or loaded.get("schema") != 1 or loaded.get("kind") != "executable_touch_net" \
			or not loaded.get("profiles") is Dictionary:
		return
	var symbol := str(loaded.get("symbol", ""))
	if OKXFeed.instrument_type(symbol).is_empty():
		return
	for minutes: int in [5, 10]:
		var profile: Variant = loaded.profiles.get(str(minutes), {})
		if profile is Dictionary and _valid_profile(profile, minutes):
			_profiles[minutes * 60] = profile.duplicate(true)
	if not _profiles.is_empty():
		_symbol = symbol


func note_quote(symbol: String, quote: Dictionary) -> void:
	if symbol == _symbol and not _window.note_quote(quote, MAX_QUOTE_AGE_MS):
		suspend()


func note_trade(symbol: String, trade: Dictionary) -> void:
	if symbol == _symbol:
		_window.note_trade(trade, MAX_QUOTE_AGE_MS)


func suspend() -> void:
	_window.clear()
	_results.clear()
	_candidate.clear()
	_last_clock = 0


func has_active_window(now_ms: int) -> bool:
	return now_ms < _available_from


func update(now_ms: int, context: Dictionary) -> Dictionary:
	var horizon := int(context.get("horizon_seconds", 0))
	var profile: Dictionary = _profiles.get(horizon, {})
	if profile.is_empty() or context.get("symbol") != _symbol:
		return _status({}, "collecting", "该品种和时长还没有独立验证结果")
	if not context.get("live", false) or (_last_clock > 0 and now_ms < _last_clock):
		suspend()
		return _status(profile, "stale", "等待实时 WebSocket 盘口")
	_last_clock = now_ms
	_window.set_trade_stream(now_ms, bool(context.get("trades_online", false)))
	if not context.get("trades_online", false):
		_candidate.clear()
		_results.clear()
		return _status(profile, "stale", "实时逐笔订阅不可用")
	if profile.validation_status != "passed":
		var note := "独立回测未达到发布条件" if profile.validation_status == "failed" else "正在收集独立验证样本"
		return _status(profile, "observe", note)
	if not context.get("allow_entries", true):
		return _status(profile, "observe", "已有一笔试单在观察窗口内")
	var latest := _window.book_at(now_ms, MAX_QUOTE_AGE_MS)
	if latest.is_empty():
		_candidate.clear()
		return _status(profile, "stale", "双边报价缺失或过期")
	if not _candidate.is_empty():
		if now_ms < int(_candidate.expiry_ts) and _candidate.horizon_seconds == horizon:
			if _admissible_book(latest, profile, _candidate.direction):
				return _candidate.duplicate()
			_candidate.clear()
			return _status(profile, "observe", "盘口价差或可见数量变化，候选撤回")
		if now_ms >= int(_candidate.expiry_ts):
			_candidate.clear()
	if now_ms < _available_from:
		return _status(profile, "observe", "上一候选仍在计划持有窗口内")
	if now_ms - _window.trade_stream_since < 300_000:
		return _status(profile, "collecting", "等待连续 5 分钟的实时逐笔")
	var cadence := int(profile.decision_ms)
	var origin := now_ms - posmod(now_ms, cadence)
	var expiry := origin + int(profile.entry_latency_ms)
	if now_ms >= expiry or now_ms - origin > MAX_QUOTE_AGE_MS:
		return _status(profile, "observe", "等待下一个完整的观察时点")
	if _results.get(horizon) == origin:
		return _status(profile, "observe", "本轮无新的合格候选")
	_results[horizon] = origin
	var hold_end := origin + int(profile.horizon_ms) + int(profile.exit_latency_ms)
	if bool(profile.get("guard_funding_hour", true)) and hold_end - expiry >= 3_600_000 - posmod(expiry, 3_600_000):
		return _status(profile, "observe", "预计持有期间跨过资金费防护时点")
	if origin - _window.trade_stream_since < 300_000:
		return _status(profile, "collecting", "等待完整的逐笔回看窗口")
	var book := _window.book_at(origin, MAX_QUOTE_AGE_MS)
	var features := _window.features(origin, book, MAX_QUOTE_AGE_MS, RETURNS_SECONDS, FLOW_SECONDS)
	if features.is_empty():
		return _status(profile, "collecting", "等待各回看时点的新鲜报价")
	var long_net := _net_score(profile.model.long, features)
	var short_net := _net_score(profile.model.short, features)
	var edge := maxf(long_net, short_net)
	if not (is_finite(long_net) and is_finite(short_net)) or minf(long_net, short_net) > SCORE_EPSILON \
			or edge <= SCORE_EPSILON or edge < float(profile.min_net_bp):
		return _status(profile, "observe", "扣费后优势不足或双向估计冲突")
	var direction := "up" if long_net > short_net else "down"
	if not _admissible_book(book, profile, direction) or not _admissible_book(latest, profile, direction):
		return _status(profile, "observe", "当前价差或买卖一数量无法支持试单")
	var cost := float(features.spread_bp) + 2.0 * float(profile.fee_bp)
	_candidate = _status(profile, "candidate", "方向候选已满足独立验证规则")
	_candidate.merge({"direction": direction, "horizon_seconds": horizon, "origin_ts": origin, "expiry_ts": expiry,
		"hold_until_ts": hold_end, "cost_bp": cost, "net_edge_bp": edge})
	_available_from = hold_end
	return _candidate.duplicate()


static func _admissible_book(book: Dictionary, profile: Dictionary, direction: String) -> bool:
	var spread: float = 20_000.0 * (book.ask - book.bid) / (book.ask + book.bid)
	var depth := float(book.ask_size if direction == "up" else book.bid_size)
	return spread <= float(profile.max_spread_bp) and depth >= float(profile.quantity)


static func _net_score(model: Dictionary, features: Dictionary) -> float:
	var result := float(model.intercept_bp)
	for name: String in model.weights:
		result += float(model.weights[name]) * float(features[name])
	return result


static func _status(profile: Dictionary, state: String, reason: String) -> Dictionary:
	var validation: String = profile.get("validation_status", "sampling")
	return {"state": state, "reason": reason, "validation_status": validation, "paper_only": validation != "passed",
		"validation_count": int(profile.get("validation_count", 0)), "validation_days": int(profile.get("validation_days", 0)),
		"validation_sample_days": int(profile.get("validation_sample_days", profile.get("validation_days", 0))),
		"validation_sample_hours": float(profile.get("validation_sample_hours", 0.0)),
		"validation_accuracy": float(profile.get("validation_accuracy", -1.0)),
		"validation_win_rate": float(profile.get("validation_win_rate", -1.0)),
		"validation_net_bp": float(profile.get("validation_net_bp", 0.0))}


static func _valid_profile(profile: Dictionary, minutes: int) -> bool:
	if profile.get("horizon_ms") != 60_000 * minutes or profile.get("max_quote_age_ms") != MAX_QUOTE_AGE_MS \
			or profile.get("validation_status") not in ["passed", "failed", "sampling"]:
		return false
	for key: String in ["decision_ms", "entry_latency_ms", "exit_latency_ms", "fee_bp", "quantity", "max_spread_bp", "min_net_bp"]:
		if not _number(profile.get(key)):
			return false
	for key: String in ["decision_ms", "entry_latency_ms", "exit_latency_ms"]:
		if profile[key] < 1_000 or fposmod(float(profile[key]), 1_000.0) != 0.0:
			return false
	if profile.fee_bp < 0.0 or profile.quantity <= 0.0 or profile.max_spread_bp <= 0.0 or not profile.get("model") is Dictionary:
		return false
	for side: String in ["long", "short"]:
		var item: Variant = profile.model.get(side)
		if not item is Dictionary or not _number(item.get("intercept_bp")) or not item.get("weights") is Dictionary:
			return false
		for name: Variant in item.weights:
			if name not in FEATURES or not _number(item.weights[name]):
				return false
	if profile.validation_status == "passed":
		for key: String in ["validation_count", "validation_days", "validation_accuracy", "validation_win_rate", "validation_net_bp", "stress_net_usdt"]:
			if not _number(profile.get(key)):
				return false
		if profile.validation_count < 24 or profile.validation_days < 4 or profile.validation_net_bp <= 0.0 \
				or profile.stress_net_usdt <= 0.0 or profile.validation_accuracy <= 0.5 or profile.validation_accuracy > 1.0 \
				or profile.validation_win_rate < 0.0 or profile.validation_win_rate > 1.0:
			return false
	return true


static func _number(value: Variant) -> bool:
	return (value is int or value is float) and is_finite(float(value))


static func _read_profile() -> Variant:
	return JSON.parse_string(FileAccess.get_file_as_string(PROFILE_PATH)) if FileAccess.file_exists(PROFILE_PATH) else {}
