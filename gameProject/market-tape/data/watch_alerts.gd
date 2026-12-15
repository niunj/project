extends RefCounted

signal alert_received(event: Dictionary)

const WatchList := preload("res://data/watch_list.gd")
const WatchSignal := preload("res://data/watch_signal.gd")
const AndroidNotifications := preload("res://data/android_notifications.gd")
const DEFAULT_MAX_AGE_MS := 2_000
const DEFAULT_COOLDOWN_MS := 60_000
const LINUX_NOTIFY := "/usr/bin/notify-send"

var _profiles: Dictionary = {}
var _last_notification: Dictionary = {}
var _desktop_enabled: bool
var _desktop_delivery: Callable


func _init(profiles: Array = [], desktop_enabled: bool = true, desktop_delivery: Callable = Callable()) -> void:
	_desktop_enabled = desktop_enabled
	_desktop_delivery = desktop_delivery
	for profile: Variant in profiles:
		if profile is Dictionary:
			install_verified(profile, profile)


# Only a trusted validator installs profiles. Candidate payloads cannot supply their own evidence.
func install_verified(instrument: Dictionary, profile: Dictionary) -> bool:
	var symbol_key := WatchList.key(instrument)
	var id := str(profile.get("id", ""))
	var direction := str(profile.get("direction", ""))
	var horizon: Variant = profile.get("horizon_seconds", 0)
	var n: Variant = profile.get("n", 0)
	var days: Variant = profile.get("days", 0)
	var accuracy: Variant = profile.get("hit_rate")
	var lower: Variant = profile.get("lower_bound")
	var max_age: Variant = profile.get("max_age_ms", DEFAULT_MAX_AGE_MS)
	var cooldown: Variant = profile.get("cooldown_ms", DEFAULT_COOLDOWN_MS)
	if (symbol_key.is_empty() or id.is_empty() or not direction in ["up", "down"]
			or not horizon is int or horizon <= 0 or not n is int or not days is int
			or n < WatchSignal.MIN_COUNT or days < WatchSignal.MIN_DAYS or n < days
			or not _finite_number(accuracy) or not _finite_number(lower)
			or lower <= WatchSignal.MIN_LOWER_BOUND or accuracy < WatchSignal.MIN_HIT_RATE
			or accuracy < lower or accuracy > 1.0
			or not max_age is int or max_age <= 0 or not cooldown is int or cooldown <= 0):
		return false
	var by_profile: Dictionary = _profiles.get(symbol_key, {})
	var by_direction: Dictionary = by_profile.get(id, {})
	by_direction[direction] = {"horizon_seconds": horizon, "n": n, "days": days,
		"hit_rate": accuracy, "lower_bound": lower, "max_age_ms": max_age, "cooldown_ms": cooldown}
	by_profile[id] = by_direction
	_profiles[symbol_key] = by_profile
	return true


func revoke(instrument: Dictionary, profile_id: String = "", direction: String = "") -> void:
	var symbol_key := WatchList.key(instrument)
	if profile_id.is_empty():
		_profiles.erase(symbol_key)
		return
	var by_profile: Dictionary = _profiles.get(symbol_key, {})
	if direction.is_empty():
		by_profile.erase(profile_id)
		return
	var by_direction: Dictionary = by_profile.get(profile_id, {})
	by_direction.erase(direction)
	if by_direction.is_empty():
		by_profile.erase(profile_id)


func try_publish(instrument: Dictionary, candidate: Dictionary, now_ms: int = -1) -> bool:
	if candidate.get("source") != "live":
		return false
	var symbol_key := WatchList.key(instrument)
	var by_profile: Dictionary = _profiles.get(symbol_key, {})
	var profile_id := str(candidate.get("profile_id", ""))
	var by_direction: Dictionary = by_profile.get(profile_id, {})
	var direction := str(candidate.get("direction", ""))
	var profile: Dictionary = by_direction.get(direction, {})
	if profile.is_empty() or candidate.get("horizon_seconds", 0) != profile.horizon_seconds:
		return false
	var ts: Variant = candidate.get("ts", 0)
	var bid: Variant = candidate.get("bid")
	var ask: Variant = candidate.get("ask")
	if not ts is int or ts <= 0 or not _finite_number(bid) or not _finite_number(ask) or bid <= 0.0 or ask <= bid:
		return false
	var clock := int(Time.get_unix_time_from_system() * 1_000.0) if now_ms == -1 else now_ms
	var age: int = clock - ts
	if age < 0 or age > profile.max_age_ms or age >= float(profile.horizon_seconds) * 1_000.0:
		return false
	var previous: Dictionary = _last_notification.get(symbol_key, {})
	if not previous.is_empty() and (ts <= previous.ts or clock - int(previous.emitted_at_ms) < profile.cooldown_ms):
		return false

	var provider := symbol_key.get_slice(":", 0)
	var symbol := symbol_key.get_slice(":", 1)
	var kind := "跨市场领先" if profile_id == "cross_venue_lead_5s_v1" else "方向"
	var title := "%s · %d 秒%s提醒" % [symbol, profile.horizon_seconds, kind]
	var message := "%s · 历史命中 %.1f%% · %d 个样本 · %d 天达到 80%%" % [
		"看涨" if direction == "up" else "看跌", float(profile.hit_rate) * 100.0, profile.n, profile.days]
	var event := {"title": title, "message": message, "symbol": symbol, "provider": provider,
		"direction": direction, "ts": ts, "emitted_at_ms": clock, "profile_id": profile_id,
		"horizon_seconds": profile.horizon_seconds, "bid": bid, "ask": ask,
		"hit_rate": profile.hit_rate, "lower_bound": profile.lower_bound, "n": profile.n, "days": profile.days}
	_last_notification[symbol_key] = {"ts": ts, "emitted_at_ms": clock}
	alert_received.emit(event)
	_deliver_notification(title, message)
	return true


func _deliver_notification(title: String, message: String) -> void:
	if _desktop_delivery.is_valid():
		_desktop_delivery.call(title, message)
	elif OS.has_feature("android"):
		AndroidNotifications.post(title, message)
	elif (_desktop_enabled and OS.get_name() == "Linux" and DisplayServer.get_name() != "headless"
			and FileAccess.file_exists(LINUX_NOTIFY)):
		OS.create_process(LINUX_NOTIFY, PackedStringArray(["--app-name=成交脉冲图", "--", title, message]), false)


static func _finite_number(value: Variant) -> bool:
	return (value is int or value is float) and is_finite(float(value))
