extends SceneTree

const WatchSignal := preload("res://data/watch_signal.gd")
const WatchAlerts := preload("res://data/watch_alerts.gd")
const DAY := 86_400_000
const BASE := DAY * 20_793
const ASSET := {"provider": "okx", "market": "crypto", "symbol": "ANTHROPIC-USDT-SWAP", "name": "Anthropic"}

var _failures: Array[String] = []
var _delivered: Array[Dictionary] = []


func _initialize() -> void:
	_test_past_only_verification()
	_test_repeated_daily_target()
	_test_movement_and_timing()
	for failure: String in _failures:
		printerr(failure)
	if _failures.is_empty():
		print("Watch signal passed: causal scoring, spread crossings, persistence, direction and alert admission")
	quit(0 if _failures.is_empty() else 1)


func _test_past_only_verification() -> void:
	var tracker := WatchSignal.new()
	var evidence := {}
	for day in range(3):
		var code := str((BASE + day * DAY) / DAY)
		for index in range(38):
			var stamp := BASE + day * DAY + index * 10_000
			tracker.observe(_quote(stamp, 100.0, 100.01, 100.0, 7.0), stamp)
			_expect(tracker.tick(stamp).is_empty(), "incomplete days triggered a real alert")
			var maturity := stamp + 5_000
			var hit: bool = index < 31
			var end_bid: float = 100.02 if hit else 100.0
			tracker.observe(_quote(maturity, end_bid, end_bid + 0.01, 6.0, 7.0), maturity)
			_expect(tracker.tick(maturity).is_empty(), "maturing a sample turned into a new alert")
		evidence[code] = {"up": [31, 38]}
	_expect(tracker.snapshot() == evidence, "completed signals did not produce the expected daily evidence")
	var restored := WatchSignal.new()
	restored.restore(tracker.snapshot())
	var now := BASE + DAY * 3
	var stats: Dictionary = restored.evidence("up", now)
	_expect(stats.verified and stats.n == 114 and stats.days == 3, "saved prior evidence did not qualify")
	_expect(not restored.evidence("down", now).verified, "upside verification also enabled downside signals")
	restored.observe(_quote(now, 100.0, 100.01, 100.0, 7.0), now)
	var signal_event := restored.tick(now)
	_expect(not signal_event.is_empty(), "verified history did not produce an event under the same trigger")
	if signal_event.is_empty():
		return
	var router := WatchAlerts.new([], false)
	router.alert_received.connect(func(event: Dictionary) -> void: _delivered.append(event))
	_expect(router.install_verified(ASSET, signal_event.profile)
		and router.try_publish(ASSET, signal_event.candidate, now)
		and _delivered.size() == 1 and _delivered[0].direction == "up",
		"qualified monitor event did not reach the local notification router")
	_expect(restored.tick(now + 100).is_empty(), "duplicate evaluation emitted another same-window candidate")
	_expect(not restored.evidence("up", now + DAY * 15).verified, "expired history kept alert permission")


func _test_movement_and_timing() -> void:
	var tracker := WatchSignal.new()
	var stamp := BASE
	tracker.observe(_quote(stamp, 100.0, 100.01, 3.0, 100.0), stamp)
	tracker.tick(stamp)
	# These quotes move in the predicted direction without strictly clearing the initial bid.
	tracker.observe(_quote(stamp + 5_000, 99.99, 100.0, 5.0, 5.0), stamp + 5_000)
	tracker.tick(stamp + 5_000)
	stamp += 10_000
	tracker.observe(_quote(stamp, 100.0, 100.01, 3.0, 100.0), stamp)
	tracker.tick(stamp)
	tracker.tick(stamp + 5_000)
	stamp += 10_000
	tracker.observe(_quote(stamp, 100.0, 100.01, 3.0, 100.0), stamp)
	tracker.tick(stamp)
	tracker.observe(_quote(stamp + 5_000, 99.98, 99.99, 5.0, 5.0), stamp + 5_000)
	tracker.tick(stamp + 5_000)
	var saved: Dictionary = tracker.snapshot()
	_expect(saved.values()[0].down == [1, 3], "equal-spread or missing outcomes were incorrectly counted as hits")
	var invalid := WatchSignal.new()
	invalid.observe(_quote(stamp - 3_000, 100.0, 100.01, 100.0, 3.0), stamp)
	invalid.tick(stamp)
	invalid.tick(stamp + 5_000)
	_expect(invalid.snapshot().is_empty(), "a stale exchange quote started an evaluation")


func _test_repeated_daily_target() -> void:
	var tracker := WatchSignal.new()
	@warning_ignore("integer_division")
	var day := BASE / DAY
	var saved := {
		str(day - 3): {"up": [76, 100]},
		str(day - 2): {"up": [90, 100]},
		str(day - 1): {"up": [92, 100]},
	}
	tracker.restore(saved)
	var stats := tracker.evidence("up", BASE)
	_expect(stats.hit_rate > 0.80 and stats.days == 2 and not stats.verified,
		"A high pooled rate alone cannot replace repeat verification on separate dates")


func _quote(stamp: int, bid: float, ask: float, bid_size: float, ask_size: float) -> Dictionary:
	return {"ts": stamp, "bid": bid, "ask": ask, "bid_size": bid_size, "ask_size": ask_size}


func _expect(condition: bool, message: String) -> void:
	if not condition:
		_failures.append(message)
