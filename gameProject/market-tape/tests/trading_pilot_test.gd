extends SceneTree

const Pilot := preload("res://data/trading_pilot.gd")
const CONTEXT := {"symbol": Pilot.SYMBOL, "live": true}
const BASE := 1_800_000_300_000
const FIXTURE := {"schema": 1, "symbol": Pilot.SYMBOL, "horizon_ms": 900_000, "version": "fixture",
	"weights": {"ret_60s_bp": 0.0}, "intercept_bp": 50.0, "quantity": 1.0, "fee_bp": 5.0,
	"min_net_bp": 0.0, "max_spread_bp": 25.0, "decision_ms": 60_000,
	"entry_latency_ms": 5_000, "exit_latency_ms": 5_000, "max_quote_age_ms": 2_000, "guard_funding_hour": true}

var _failures := 0


func _initialize() -> void:
	var path := "user://paper-fixture-%d.jsonl" % Time.get_ticks_usec()
	var pilot := Pilot.new(FIXTURE, path)
	_prime(pilot, BASE)
	var guidance := pilot.update(BASE, CONTEXT)
	_expect(guidance.state == "candidate" and guidance.direction == "up" and guidance.paper_only,
		"A qualified move produces paper guidance")
	_expect(guidance.origin_ts == BASE and guidance.expiry_ts == BASE + 905_000, "Guide is timestamped")
	var entry_time := BASE + 5_000
	_quote(pilot, entry_time - 5, 99.98, 100.01)
	_quote(pilot, entry_time + 20, 105.0, 106.0)
	var entered := pilot.update(entry_time + 250, CONTEXT)
	_expect(entered.get("entry_px") == 100.01, "Fill uses the last arrived ask at execution time, not future quotes")
	var exit_time := BASE + 905_000
	_quote(pilot, exit_time - 2, 100.59, 100.61)
	var settled := pilot.update(exit_time, CONTEXT)
	var expected := 100.59 - 100.01 - (100.59 + 100.01) * 0.0005
	_expect(settled.state == "expired" and settled.settled_count == 1 and is_equal_approx(settled.net_usdt, expected),
		"Net outcome charges both fills exactly once and crosses both sides")
	_expect(Pilot.new(FIXTURE, path).update(BASE, CONTEXT).settled_count == 1, "Settled outcomes survive reload")

	var missing := Pilot.new(FIXTURE, path)
	_prime(missing, BASE)
	missing.update(BASE, CONTEXT)
	_quote(missing, entry_time, 99.98, 100.01, 0.5)
	_expect(missing.update(entry_time, CONTEXT).reason.contains("无足量"), "Thin displayed size records no fill")
	var disconnected := Pilot.new(FIXTURE, path)
	_prime(disconnected, BASE)
	disconnected.update(BASE, CONTEXT)
	_quote(disconnected, entry_time, 99.98, 100.01)
	disconnected.update(entry_time, CONTEXT)
	disconnected.suspend()
	var log := FileAccess.get_file_as_string(path)
	_expect("missing_exit" in log and "no_fill" in log, "Missing outcomes remain in the ledger")
	_expect(Pilot.new(FIXTURE, path).update(BASE + 1000, CONTEXT).reason.contains("未核实"),
		"Reload blocks new paper exposure after an unresolved exit")
	DirAccess.remove_absolute(ProjectSettings.globalize_path(path))

	var short_profile := FIXTURE.duplicate(true)
	short_profile.intercept_bp = -50.0
	var short_pilot := Pilot.new(short_profile, "")
	_prime(short_pilot, BASE)
	_expect(short_pilot.update(BASE, CONTEXT).direction == "down", "Negative edge creates a short paper candidate")
	_quote(short_pilot, entry_time, 99.98, 100.01)
	_expect(short_pilot.update(entry_time, CONTEXT).entry_px == 99.98, "Short simulation sells at the known bid")
	_quote(short_pilot, exit_time, 98.59, 98.61)
	_expect(is_equal_approx(short_pilot.update(exit_time, CONTEXT).net_usdt,
		99.98 - 98.61 - (99.98 + 98.61) * 0.0005), "Short simulation buys back at the ask and charges both fees")

	var guard := Pilot.new(FIXTURE, "")
	var before_hour := BASE - posmod(BASE, 3_600_000) + 3_300_000
	_prime(guard, before_hour)
	_expect(guard.update(before_hour, CONTEXT).state == "no_trade", "Paper trades avoid funding boundary crossings")
	var status_profile := FIXTURE.duplicate(true)
	status_profile.entry_latency_ms = 1_000
	var delayed := Pilot.new(status_profile, "")
	_prime(delayed, BASE)
	_expect(delayed.update(BASE + 1_000, CONTEXT).reason.contains("超过"), "A late computation cannot backdate entry")
	if _failures == 0:
		print("Trading pilot passed: as-of fills, round-trip fees, restart, missed outcomes")
	quit(mini(_failures, 1))


func _prime(pilot: Pilot, origin: int) -> void:
	for age: int in [900_000, 300_000, 60_000, 0]:
		_quote(pilot, origin - age, 99.99, 100.01)


func _quote(pilot: Pilot, ts: int, bid: float, ask: float, ask_size: float = 5.0) -> void:
	pilot.note_quote(Pilot.SYMBOL, {"source": "live", "ts": ts, "received_ts": ts,
		"bid": bid, "ask": ask, "bid_size": 5.0, "ask_size": ask_size})


func _expect(condition: bool, name: String) -> void:
	if not condition:
		_failures += 1
		printerr("FAIL: ", name)
