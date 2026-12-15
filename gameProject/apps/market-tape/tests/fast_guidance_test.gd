extends SceneTree

const FastGuidance := preload("res://data/fast_guidance.gd")
const LiveWindow := preload("res://data/live_market_window.gd")
const SYMBOL := "NVDA-USDT-SWAP"
const CLOCK := 1_800_000_300_000
const BASE := {"symbol": SYMBOL, "live": true, "trades_online": true, "horizon_seconds": 300}

var _failed := 0


func _initialize() -> void:
	var validation := _definition("failed")
	var failed := FastGuidance.new(validation)
	_prime(failed)
	var closed := failed.update(CLOCK, BASE)
	_expect(closed.state == "observe" and not closed.has("direction") and closed.validation_count == 40,
		"A failed model returns evidence but cannot emit a direction")

	var released := FastGuidance.new(_definition("passed"))
	_prime(released)
	var signal_result := released.update(CLOCK, BASE)
	_expect(signal_result.state == "candidate" and signal_result.direction == "up", "Qualified five-minute candidate")
	_expect(signal_result.expiry_ts == CLOCK + 5_000 and signal_result.hold_until_ts == CLOCK + 305_000,
		"The entry deadline and planned exit are separate")
	_expect(signal_result.net_edge_bp == 7.0 and signal_result.cost_bp > 7.0,
		"Already-net forecasts do not incur the estimated costs twice")
	_expect(released.update(CLOCK + 2_500, BASE).state == "stale", "A cached candidate expires with its quote")
	var ten_context := BASE.duplicate()
	ten_context.horizon_seconds = 600
	var ten := FastGuidance.new(_definition("passed"))
	_prime(ten)
	var ten_result := ten.update(CLOCK, ten_context)
	_expect(ten_result.state == "candidate" and ten_result.direction == "down", "Ten-minute policy uses its own scores")
	_expect(not ten.update(CLOCK, BASE).has("direction"), "A second horizon cannot create an overlapping candidate")

	var conflicting := _definition("passed")
	conflicting.profiles["5"].model.short.intercept_bp = 4.0
	var mixed := FastGuidance.new(conflicting)
	_prime(mixed)
	_expect(mixed.update(CLOCK, BASE).state == "observe", "Two positive side estimates are treated as conflicting")

	var live := LiveWindow.new()
	for age: int in [900_000, 300_000, 60_000, 30_000, 0]:
		live.note_quote(_book(CLOCK - age), 2_000)
	var begin := CLOCK - 60_000
	_tape_trade(live, begin, "first", 1)
	_tape_trade(live, begin + 1, "second", 1)
	_tape_trade(live, CLOCK, "third", -1)
	_tape_trade(live, CLOCK, "third", -1)
	_tape_trade(live, CLOCK + 1, "future", -1)
	var features := live.features(CLOCK, live.book_at(CLOCK, 2_000), 2_000, [30, 60, 300, 900], [60, 300])
	_expect(is_equal_approx(features.flow_60s, 0.0) and is_equal_approx(features.flow_300s, 1.0 / 3.0),
		"Trade windows exclude the left edge, future arrivals and duplicate trades")
	if _failed == 0:
		print("Fast guidance passed: horizon isolation, withheld directions, fees, book freshness and causal trade windows")
	quit(mini(1, _failed))


func _prime(engine: FastGuidance) -> void:
	engine.update(CLOCK - 900_000, BASE)
	for age: int in [900_000, 300_000, 60_000, 30_000, 0]:
		engine.note_quote(SYMBOL, _book(CLOCK - age))


static func _definition(validation: String) -> Dictionary:
	var profile := {"horizon_ms": 300_000, "max_quote_age_ms": 2_000, "validation_status": validation,
		"decision_ms": 30_000, "entry_latency_ms": 5_000, "exit_latency_ms": 5_000, "fee_bp": 5.0,
		"quantity": 1.0, "max_spread_bp": 5.0, "min_net_bp": 1.0, "validation_count": 40, "validation_days": 6,
		"validation_accuracy": 0.75, "validation_win_rate": 0.65, "validation_net_bp": 2.0, "stress_net_usdt": 1.0,
		"model": {"long": {"weights": {}, "intercept_bp": 7.0}, "short": {"weights": {}, "intercept_bp": -5.0}}}
	var ten := profile.duplicate(true)
	ten.horizon_ms = 600_000
	ten.model.long.intercept_bp = -7.0
	ten.model.short.intercept_bp = 3.0
	return {"schema": 1, "kind": "executable_touch_net", "symbol": SYMBOL, "profiles": {"5": profile, "10": ten}}


static func _book(at_ms: int) -> Dictionary:
	return {"ts": at_ms, "received_ts": at_ms, "bid": 99.99, "ask": 100.01, "bid_size": 3.0, "ask_size": 3.0,
		"source": "live"}


static func _tape_trade(window: LiveWindow, at_ms: int, id: String, side: int) -> void:
	window.note_trade({"ts": at_ms, "received_ts": at_ms, "side": side, "price": 100.0, "size": 1.0,
		"trade_id": id, "source": "live"}, 2_000)


func _expect(condition: bool, message: String) -> void:
	if not condition:
		printerr(message)
		_failed += 1
