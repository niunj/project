extends SceneTree

const DirectionFrequency := preload("res://data/direction_frequency.gd")
const START := 1_800_000_000_000
const MINUTE := 60_000

var failures: Array[String] = []


func _initialize() -> void:
	_test_baseline_and_cutoff()
	_test_gap_and_freshness()
	_test_history_epoch()
	_test_horizons()
	if failures.is_empty():
		print("Direction frequency passed: historical counts, causal cutoffs, gaps, cache epochs, horizons")
	else:
		for failure in failures:
			printerr(failure)
	quit(0 if failures.is_empty() else 1)


func _test_baseline_and_cutoff() -> void:
	var frequency := DirectionFrequency.new()
	var tape := _minute_tape(36)
	var end := START + 36 * MINUTE
	var result := frequency.estimate(tape, end + 1, 60)
	_expect(result.get("count") == 36 and result.get("up_count") == 12
		and result.get("down_count") == 12 and result.get("flat_count") == 12, "incorrect historical direction counts")
	if not result.is_empty():
		_expect(is_equal_approx(result.up + result.down + result.flat, 1.0), "probabilities did not sum to one")
		_expect(result.lookback_first_ts == START and result.lookback_last_ts == end, "wrong observed bounds")
	tape.append({"ts": end + 15_000, "price": 200.0})
	_expect(frequency.estimate(tape, end + 1, 60) == result, "future tape changed an earlier estimate")
	var before_expiry := frequency.estimate(tape, end, 60)
	_expect(before_expiry.get("count") == 35 and before_expiry.get("lookback_last_ts") < end,
		"an outcome at the current observation instant was counted as prior")
	_expect(frequency.estimate(tape, START + 29 * MINUTE + 1, 60).is_empty(), "thin sample yielded a probability")
	_expect(frequency.estimate(tape, START - 1, 60).is_empty(), "prehistory yielded a probability")


func _test_gap_and_freshness() -> void:
	var frequency := DirectionFrequency.new()
	var tape := _minute_tape(36)
	var end := START + 36 * MINUTE
	for index in range(23, 20, -1):
		tape.remove_at(index)
	var with_gap := frequency.estimate(tape, end + 1, 60)
	_expect(with_gap.get("count") == 35, "a 60-second continuous-session gap was accepted")
	tape = _minute_tape(36)
	tape.remove_at(24)
	var with_old_print := frequency.estimate(tape, end + 1, 60)
	_expect(with_old_print.get("count") == 34, "a stale observation at a shared time boundary was accepted")


func _test_history_epoch() -> void:
	var frequency := DirectionFrequency.new()
	var tape := _minute_tape(36)
	var end := START + 36 * MINUTE
	var current := frequency.estimate(tape, end + 1, 60, 1)
	tape.append({"ts": end + 10_000, "price": 250.0})
	_expect(frequency.estimate(tape, end + 10_001, 60, 1) == current,
		"ordinary future appends changed completed-endpoint estimates")
	tape[24].price = 99.0
	var revised := frequency.estimate(tape, end + 10_001, 60, 2)
	_expect(revised != current and revised == frequency.estimate(tape, end + 10_001, 60),
		"a history correction did not refresh the matured outcomes")


func _test_horizons() -> void:
	var frequency := DirectionFrequency.new()
	var tape: Array[Dictionary] = []
	var duration := 33 * 15 * MINUTE
	for offset in range(0, duration + 1, 30_000):
		tape.append({"ts": START + offset, "price": 50.0 + offset * 0.000002})
	for minutes in [5, 10, 15]:
		var result := frequency.estimate(tape, START + duration + 1, minutes * 60)
		var expected := floori(float(duration) / (minutes * MINUTE))
		_expect(result.get("count") == expected and result.get("up_count") == expected,
			"%s minute frequency used incorrect or overlapping windows" % minutes)
		_expect(result.get("up", 1.0) < 1.0 and result.get("down", 0.0) > 0.0,
			"smoothing returned certainty for a one-direction sample")


func _minute_tape(windows: int) -> Array[Dictionary]:
	var tape: Array[Dictionary] = [{"ts": START, "price": 100.0}]
	var price := 100.0
	for index in range(windows):
		var change := float([1.0, -1.0, 0.0][index % 3])
		for quarter in range(1, 5):
			tape.append({"ts": START + index * MINUTE + quarter * 15_000, "price": price + change * quarter / 4.0})
		price += change
	return tape


func _expect(condition: bool, failure: String) -> void:
	if not condition:
		failures.append(failure)
