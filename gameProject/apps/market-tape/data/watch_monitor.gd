extends Node

signal state_changed(key: String)
signal cross_changed(symbol_code: String, text: String, detail: String)

const WatchList := preload("res://data/watch_list.gd")
const WatchAlerts := preload("res://data/watch_alerts.gd")
const WatchFeed := preload("res://data/watch_feed.gd")
const WatchSignal := preload("res://data/watch_signal.gd")
const MarketModel := preload("res://data/market_model.gd")
const ReferenceFeed := preload("res://data/binance_reference_feed.gd")
const CrossSignal := preload("res://data/cross_venue_signal.gd")
const STORE_INTERVAL_S := 15.0
const CROSS_DISPLAY_INTERVAL_MS := 400

var evidence_path := "user://watch_evidence.cfg"
var alerts := WatchAlerts.new()
var _active: Dictionary = {}
var _starred: Dictionary = {}
var _foreground: Dictionary = {}
var _foreground_source: Node
var _okx_endpoints: Dictionary = {}
var _storage := ConfigFile.new()
var _dirty := false
var _elapsed := 0.0
var _store_elapsed := 0.0


func _ready() -> void:
	_storage.load(evidence_path)


func set_items(items: Array[Dictionary]) -> void:
	_starred.clear()
	for item: Dictionary in items:
		var key := WatchList.key(item)
		if not key.is_empty():
			_starred[key] = item
	_reconcile()


func set_foreground(instrument: Dictionary, source: Node) -> void:
	_foreground = instrument.duplicate() if instrument.get("provider") == "okx" and is_instance_valid(source) else {}
	_foreground_source = source if not _foreground.is_empty() else null
	_reconcile()


func set_okx_endpoints(endpoints: Dictionary) -> void:
	if _okx_endpoints == endpoints:
		return
	_okx_endpoints = endpoints.duplicate()
	for key: String in _active.keys():
		var watch: Dictionary = _active[key]
		if watch.instrument.provider == "okx" and not watch.foreground:
			_bind_local(key, watch, null)


func _reconcile() -> void:
	var desired: Dictionary = _starred.duplicate()
	var selected := WatchList.key(_foreground)
	if not selected.is_empty():
		desired[selected] = _foreground
	for key: String in _active.keys():
		if desired.has(key):
			continue
		_stop(key)
	for key: String in desired:
		var viewed: bool = key == selected and is_instance_valid(_foreground_source)
		var source: Node = _foreground_source if viewed else null
		if not _active.has(key):
			_start(key, desired[key])
		var watch: Dictionary = _active[key]
		watch["notify"] = _starred.has(key)
		if not is_instance_valid(watch.feed) or watch.foreground != viewed \
				or (viewed and watch.feed != _foreground_source):
			_bind_local(key, watch, source)
		if viewed:
			cross_changed.emit(str(watch.instrument.symbol), watch.cross_text, watch.cross_detail)


func details(instrument: Dictionary, now_ms: int = -1) -> String:
	if now_ms < 0:
		now_ms = _now_ms()
	var watch: Dictionary = _active.get(WatchList.key(instrument), {})
	if watch.is_empty():
		return ""
	if quotes_only(watch.instrument):
		return "%s · 观察行情" % watch.status
	if watch.get("receipt_only", false):
		return "富途盘口缺少交易所时间 · 仅关注"
	if watch.has("cross_tracker"):
		var cross_tracker: RefCounted = watch.cross_tracker
		var cross_up: Dictionary = cross_tracker.evidence("up", now_ms)
		var cross_down: Dictionary = cross_tracker.evidence("down", now_ms)
		return "%s · 累计 上 %d / 下 %d" % [watch.cross_text, cross_up.observed, cross_down.observed]
	var signal_model: RefCounted = watch.signal_model
	var up: Dictionary = signal_model.evidence("up", now_ms)
	var down: Dictionary = signal_model.evidence("down", now_ms)
	if up.verified and down.verified:
		return "%s · 可提醒双向" % watch.status
	if up.verified or down.verified:
		return "%s · 可提醒%s" % [watch.status, "向上" if up.verified else "向下"]
	return "%s · 验证中 上 %d / 下 %d" % [watch.status, up.observed, down.observed]


static func quotes_only(instrument: Dictionary) -> bool:
	return instrument.get("market") in ["okx_stocks", "options"] \
		and instrument.get("symbol") != MarketModel.ANTHROPIC_INSTRUMENT


func _start(key: String, instrument: Dictionary) -> void:
	var tracker := _restore_tracker(key, WatchSignal.PROFILE)
	var watch := {"instrument": instrument, "signal_model": tracker, "feed": null, "foreground": false,
		"bindings": [], "status": "连接中", "cross_text": "此交易对暂无同标的参考行情", "cross_detail": ""}
	_active[key] = watch
	if quotes_only(instrument) or ReferenceFeed.mapping(str(instrument.symbol)).is_empty() or instrument.provider != "okx":
		return
	watch["cross"] = CrossSignal.new()
	watch["cross_tracker"] = _restore_tracker(key, CrossSignal.PROFILE)
	watch["cross_direction"] = ""
	watch["cross_next"] = 0
	watch["cross_display_at"] = 0
	watch["cross_recent"] = {}
	watch["reference_status"] = "等待 Binance 参考行情"
	watch.cross_text = watch.reference_status
	var reference := ReferenceFeed.new()
	watch["reference_feed"] = reference
	add_child(reference)
	reference.trade_received.connect(_on_reference_trade.bind(key, reference))
	reference.status_changed.connect(_on_reference_status.bind(key, reference))
	reference.start(instrument)


func _restore_tracker(key: String, profile: String) -> RefCounted:
	var tracker := WatchSignal.new(profile)
	var saved: Variant = _storage.get_value(profile, key, {})
	if saved is Dictionary:
		tracker.restore(saved)
	return tracker


func _bind_local(key: String, watch: Dictionary, viewed: Node) -> void:
	_unbind_local(watch)
	var local: Node = viewed
	watch.foreground = is_instance_valid(viewed)
	if not watch.foreground:
		local = WatchFeed.new()
		add_child(local)
	watch.feed = local
	var bindings: Array = [
		[&"quote_received", _on_local_quote.bind(key, local)],
		[&"status_changed", _on_local_status.bind(key, local)],
	]
	if watch.has("cross"):
		bindings.append([&"trade_received", _on_local_trade.bind(key, local)])
		if local.has_signal("market_gap"):
			bindings.append([&"market_gap", _on_local_gap.bind(key, local)])
	for binding: Array in bindings:
		local.connect(binding[0], binding[1])
	watch.bindings = bindings
	if not watch.foreground:
		local.start(watch.instrument, watch.has("cross"), _okx_endpoints)


func _unbind_local(watch: Dictionary) -> void:
	var local: Node = watch.feed
	if is_instance_valid(local):
		for binding: Array in watch.bindings:
			if local.is_connected(binding[0], binding[1]):
				local.disconnect(binding[0], binding[1])
		if not watch.foreground:
			local.stop()
			local.queue_free()
	watch.feed = null
	watch.bindings = []
	watch.signal_model.invalidate_quote()
	_reset_cross(watch)


func _stop(key: String) -> void:
	var watch: Dictionary = _active[key]
	_save_state(key, watch.signal_model)
	if watch.has("cross_tracker"):
		watch.cross_tracker.finish_missing_candidate()
		_save_state(key, watch.cross_tracker)
		watch.reference_feed.stop()
		watch.reference_feed.queue_free()
	alerts.revoke(watch.instrument)
	_unbind_local(watch)
	_active.erase(key)
	cross_changed.emit(str(watch.instrument.symbol), "", "")


func _on_local_quote(quote: Dictionary, key: String, source: Node) -> void:
	var watch: Dictionary = _active.get(key, {})
	if watch.get("feed") != source:
		return
	if watch.foreground:
		var current := quote.duplicate()
		current["provider"] = watch.instrument.provider
		current["symbol"] = watch.instrument.symbol
		current["time_basis"] = quote.get("time_basis", "exchange")
		current["received_ts"] = int(quote.get("received_ts", _now_ms()))
		_on_quote(current, key)
	else:
		_on_quote(quote, key)


func _on_local_status(message: String, key: String, source: Node) -> void:
	var watch: Dictionary = _active.get(key, {})
	if watch.get("feed") == source:
		_on_status(message, key)


func _on_local_trade(trade: Dictionary, key: String, source: Node) -> void:
	var watch: Dictionary = _active.get(key, {})
	if watch.get("feed") == source and trade.get("source") == "live":
		watch.cross.observe_okx_trade(trade, int(trade.get("received_ts", _now_ms())))


func _on_local_gap(key: String, source: Node) -> void:
	var watch: Dictionary = _active.get(key, {})
	if watch.get("feed") == source:
		watch.signal_model.invalidate_quote()
		_reset_cross(watch)


func _on_reference_trade(trade: Dictionary, key: String, source: Node) -> void:
	var watch: Dictionary = _active.get(key, {})
	if watch.get("reference_feed") == source and trade.get("okx_symbol") == watch.instrument.symbol:
		watch.cross.observe_reference(trade, int(trade.received_ts))


func _on_reference_status(text: String, key: String, source: Node) -> void:
	var watch: Dictionary = _active.get(key, {})
	if watch.get("reference_feed") == source:
		watch.reference_status = text
		_reset_cross(watch, false)
		_show_cross(key, watch, text, "OKX 实时行情独立接收。", _now_ms())


func _reset_cross(watch: Dictionary, invalidate_local: bool = true) -> void:
	if not watch.has("cross"):
		return
	watch.cross.reset()
	if invalidate_local:
		watch.cross_tracker.invalidate_quote()
	watch.cross_direction = ""
	watch.cross_recent = {}


func _on_quote(quote: Dictionary, key: String) -> void:
	if not _active.has(key) or WatchList.key(quote) != key:
		return
	var watch: Dictionary = _active[key]
	if quotes_only(watch.instrument):
		return
	var source: String = "alpaca_rest" if watch.instrument.provider == "alpaca" else "live"
	if quote.get("source") != source:
		return
	if quote.get("time_basis") != "exchange" or quote.get("inference_eligible") == false:
		watch.signal_model.invalidate_quote()
		_reset_cross(watch)
		if not watch.get("receipt_only", false):
			watch["receipt_only"] = true
			state_changed.emit(key)
		return
	if watch.get("receipt_only", false):
		watch["receipt_only"] = false
		state_changed.emit(key)
	var seen: int = int(quote.get("received_ts", _now_ms()))
	watch.signal_model.observe(quote, seen)
	if watch.has("cross"):
		watch.cross.observe_okx_quote(quote, seen)
		watch.cross_tracker.observe(quote, seen)


func _on_status(message: String, key: String) -> void:
	if _active.has(key) and _active[key].status != message:
		if not _active[key].has("cross"):
			_active[key].signal_model.invalidate_quote()
		_active[key].status = message
		state_changed.emit(key)


func _process(delta: float) -> void:
	_elapsed += delta
	_store_elapsed += delta
	if _elapsed < 0.1:
		return
	_elapsed = 0.0
	var now := _now_ms()
	for key: String in _active:
		var watch: Dictionary = _active[key]
		if quotes_only(watch.instrument):
			continue
		var tracker: RefCounted = watch.signal_model
		var before: int = tracker.revision
		var signal_event: Dictionary = tracker.tick(now)
		if before != tracker.revision:
			_save_state(key, tracker)
			state_changed.emit(key)
		if watch.notify:
			_publish(watch.instrument, signal_event, now)
		if watch.has("cross"):
			_update_cross(key, watch, now)
	if _store_elapsed >= STORE_INTERVAL_S:
		_store_elapsed = 0.0
		_flush()


func _update_cross(key: String, watch: Dictionary, now: int) -> void:
	var state: Dictionary = watch.cross.evaluate(now)
	var candidate: Dictionary = state.get("candidate", {})
	var direction := str(candidate.get("direction", ""))
	var next_direction := ""
	if not direction.is_empty() and direction != watch.cross_direction and now >= int(watch.cross_next):
		watch.cross_next = now + WatchSignal.HORIZON_MS
		next_direction = direction
	watch.cross_direction = direction
	var tracker: RefCounted = watch.cross_tracker
	var before: int = tracker.revision
	var alert: Dictionary = tracker.tick_candidate(now, next_direction)
	if before != tracker.revision:
		_save_state(key, tracker)
		state_changed.emit(key)
	if watch.notify:
		_publish(watch.instrument, alert, now)
	var text := str(state.get("status_text", watch.reference_status))
	var detail: String = watch.reference_status
	if state.has("reference_move_bp"):
		detail += "\nBinance 变动 %+.2f bp" % state.reference_move_bp
	if state.has("okx_move_bp"):
		detail += " · OKX 中间价 %+.2f bp" % state.okx_move_bp
	if state.has("local_signed_flow") and state.has("book_imbalance"):
		detail += "\nOKX 主动净额占比 %+.0f%% · 盘口不平衡 %+.0f%%" % [
			float(state.local_signed_flow) * 100.0, float(state.book_imbalance) * 100.0]
	if not direction.is_empty():
		var stats: Dictionary = tracker.evidence(direction, now)
		text = "领先候选 · %s · %s" % ["向上" if direction == "up" else "向下",
			"已通过提醒验证" if stats.verified else "验证中"]
		detail += "\n触发后按 OKX 盘口验证，%d 次样本，%d 天达到 80%%。" % [stats.n, stats.days]
		if not next_direction.is_empty():
			watch.cross_recent = {"ts": now, "detail": detail, "direction": direction}
	else:
		var recent: Dictionary = watch.cross_recent
		if not recent.is_empty() and now - int(recent.ts) <= WatchSignal.HORIZON_MS:
			text = "近期候选 · %s · 已结束" % ("向上" if recent.direction == "up" else "向下")
			detail += "\n" + str(recent.detail)
	_show_cross(key, watch, text, detail, now)


func _show_cross(key: String, watch: Dictionary, text: String, detail: String, now: int) -> void:
	if text == watch.cross_text and (detail == watch.cross_detail or now < int(watch.cross_display_at)):
		return
	watch.cross_display_at = now + CROSS_DISPLAY_INTERVAL_MS
	watch.cross_text = text
	watch.cross_detail = detail
	state_changed.emit(key)
	cross_changed.emit(str(watch.instrument.symbol), text, detail)


func _publish(instrument: Dictionary, event: Dictionary, now: int) -> void:
	if not event.is_empty() and alerts.install_verified(instrument, event.profile):
		alerts.try_publish(instrument, event.candidate, now)


func _save_state(key: String, tracker: RefCounted) -> void:
	var saved: Dictionary = tracker.snapshot()
	if saved != _storage.get_value(tracker.profile_id, key, {}):
		_storage.set_value(tracker.profile_id, key, saved)
		_dirty = true


func _flush() -> void:
	if not _dirty:
		return
	var temporary := evidence_path + ".tmp"
	if _storage.save(temporary) == OK \
			and DirAccess.rename_absolute(ProjectSettings.globalize_path(temporary),
				ProjectSettings.globalize_path(evidence_path)) == OK:
		_dirty = false


func _exit_tree() -> void:
	for key: String in _active:
		var watch: Dictionary = _active[key]
		if watch.has("cross_tracker"):
			watch.cross_tracker.finish_missing_candidate()
			_save_state(key, watch.cross_tracker)
	_flush()


static func _now_ms() -> int:
	return int(Time.get_unix_time_from_system() * 1_000.0)
