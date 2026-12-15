extends SceneTree

const WatchMonitor := preload("res://data/watch_monitor.gd")
const WatchAlerts := preload("res://data/watch_alerts.gd")
const WatchList := preload("res://data/watch_list.gd")
const CrossSignal := preload("res://data/cross_venue_signal.gd")
const DAY := 86_400_000
const NOW := 20_793 * DAY + 3_200_000
const ASSET := {"provider": "okx", "market": "crypto", "symbol": "BTC-USDT", "name": "比特币"}
const OTHER := {"provider": "okx", "market": "crypto", "symbol": "ETH-USDT", "name": "以太坊"}


class ForegroundBook extends Node:
	signal quote_received(quote: Dictionary)
	signal trade_received(trade: Dictionary)
	signal status_changed(text: String)
	signal market_gap


var failures: Array[String] = []
var alerts: Array[Dictionary] = []


func _initialize() -> void:
	var monitor := WatchMonitor.new()
	monitor.alerts = WatchAlerts.new([], false)
	monitor.alerts.alert_received.connect(func(event: Dictionary): alerts.append(event))
	var local := ForegroundBook.new()
	var next_local := ForegroundBook.new()
	var key := WatchList.key(ASSET)
	monitor.set_foreground(ASSET, local)
	var watch: Dictionary = monitor._active[key]
	var reference: Node = watch.reference_feed
	_expect(watch.feed == local and not watch.notify, "Viewed-only crypto should reuse its chart feed")
	_seed_verified(watch.cross_tracker)
	_seed_prices(reference, local, NOW)
	monitor._update_cross(key, watch, NOW)
	_expect("领先候选" in str(watch.cross_text) and alerts.is_empty(),
		"A viewed-only symbol can show candidates without sending alerts")
	local.quote_received.emit(_quote(NOW + 5_000, 100.10, 80.0, 20.0))
	monitor._update_cross(key, watch, NOW + 5_000)
	var current_day := str(int(NOW / float(DAY)))
	_expect(watch.cross_tracker.snapshot().get(current_day, {}).get("up") == [1, 1],
		"The cross candidate should mature independently against the OKX spread")
	_expect(watch.signal_model.snapshot().is_empty(), "Cross scores must stay out of the original BBO profile")

	monitor.set_items([ASSET])
	_expect(watch.notify and watch.feed == local and watch.reference_feed == reference,
		"Starring the viewed symbol should not duplicate either venue feed")
	var second := NOW + 9_000
	_seed_prices(reference, local, second)
	monitor._update_cross(key, watch, second)
	_expect(alerts.size() == 1 and alerts[0].profile_id == CrossSignal.PROFILE
		and alerts[0].direction == "up" and "跨市场领先" in str(alerts[0].title),
		"Only the verified, starred candidate should reach the cross-venue alert route")
	local.market_gap.emit()
	_expect(not watch.cross.evaluate(second).ready, "A disconnected feed must clear prior confirmations")
	local.quote_received.emit(_quote(second + 5_000, 100.20, 90.0, 10.0))
	monitor._update_cross(key, watch, second + 5_000)
	_expect(watch.cross_tracker.snapshot().get(current_day, {}).get("up") == [1, 2],
		"A candidate interrupted by a venue gap must mature as a miss")

	monitor.set_foreground(OTHER, next_local)
	_expect(monitor._active[key].feed != local and not monitor._active[key].foreground
		and monitor._active[key].reference_feed == reference and monitor._active[WatchList.key(OTHER)].feed == next_local,
		"Switching away must detach the chart and continue the starred instrument in the background")
	monitor.set_items([])
	_expect(not monitor._active.has(key) and monitor._active.has(WatchList.key(OTHER)),
		"Removing a star should close that background session")
	monitor.set_foreground({}, null)
	_expect(monitor._active.is_empty(), "Disconnecting the chart should close the viewed-only session")
	local.free()
	next_local.free()
	monitor.free()
	for failure: String in failures:
		printerr(failure)
	if failures.is_empty():
		print("Cross watch integration passed: shared source, independent scores, notifications and switch")
	quit(0 if failures.is_empty() else 1)


func _seed_verified(tracker: RefCounted) -> void:
	var saved := {}
	var current_day := int(NOW / float(DAY))
	for offset in range(1, 4):
		saved[str(current_day - offset)] = {"up": [39, 40]}
	tracker.restore(saved)


func _seed_prices(reference: Node, local: ForegroundBook, now: int) -> void:
	for index in range(3):
		var earlier := now - 1_900 + index * 300
		reference.trade_received.emit(_reference(earlier, 100.0))
	for index in range(3):
		var later: int = [now - 720, now - 620, now - 300][index]
		reference.trade_received.emit(_reference(later, 100.06 + index * 0.01))
	local.quote_received.emit(_quote(now - 1_020, 100.0, 45.0, 45.0))
	local.quote_received.emit(_quote(now - 340, 100.01, 90.0, 10.0))
	for seen: int in [now - 450, now - 390]:
		local.trade_received.emit({"id": "fixture-%d" % seen, "ts": seen - 10,
			"received_ts": seen, "price": 100.01, "size": 0.8, "side": 1, "source": "live"})


func _reference(seen: int, price: float) -> Dictionary:
	return {"id": "ref-%d" % seen, "ts": seen - 10, "received_ts": seen,
		"price": price, "size": 1.0, "side": 1, "source": "live", "okx_symbol": ASSET.symbol}


func _quote(seen: int, mid: float, bid_size: float, ask_size: float) -> Dictionary:
	return {"ts": seen - 10, "source": "live", "received_ts": seen,
		"bid": mid - 0.01, "ask": mid + 0.01, "bid_size": bid_size, "ask_size": ask_size}


func _expect(condition: bool, description: String) -> void:
	if not condition:
		failures.append(description)
