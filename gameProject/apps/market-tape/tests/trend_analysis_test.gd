extends SceneTree

const TrendAnalysis := preload("res://data/trend_analysis.gd")
const MarketModel := preload("res://data/market_model.gd")
const START := 1_780_000_000_000

var failures: Array[String] = []


func _initialize() -> void:
	_test_direction()
	_test_cutoff_and_gaps()
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--csv="):
			_exercise_real_session(arg.trim_prefix("--csv="))
	if failures.is_empty():
		print("Trend analysis passed: observed direction, scale, robust anchors, causal cutoff, gaps")
	else:
		for message in failures:
			printerr(message)
	quit(0 if failures.is_empty() else 1)


func _test_direction() -> void:
	var market := MarketModel.new()
	for i in range(181):
		market.add_trade({"ts": START + i * 5_000, "price": 100.0 * exp(-float(i) * 0.0002),
			"size": 1.0, "id": str(i)})
	var down := TrendAnalysis.analyze(market.trades, START + 900_000)
	_expect(down.direction == "down" and down.change_pct < -2.0, "falling price readout was not down")
	_expect(down.observed_seconds == 900 and down.sample_count == 181, "full input coverage was not preserved")
	_expect(down.start_price > down.end_price and down.start_price_ts >= down.start_ts
		and down.start_price_ts < down.end_price_ts and down.end_price_ts <= down.anchor_ts,
		"observed chart segment anchors were invalid")
	var up := TrendAnalysis.analyze(_series(900, 500.0, 1.0), START + 900_000)
	var low_price := TrendAnalysis.analyze(_series(900, 0.00000012, 1.0), START + 900_000)
	_expect(up.direction == "up" and low_price.direction == "up" and is_equal_approx(up.change_pct, low_price.change_pct),
		"direction depended on the price denomination")
	var range_trades := _series(900, 10.0, 0.0)
	for i in range(range_trades.size()):
		range_trades[i].price *= 1.0 + 0.0003 * sin(i * 0.6)
	range_trades[0].price = 3.0
	range_trades[-1].price = 50.0
	var sideways := TrendAnalysis.analyze(range_trades, START + 900_000)
	_expect(sideways.direction == "range" and absf(sideways.change_pct) < 0.03,
		"endpoint outliers created a false direction")


func _test_cutoff_and_gaps() -> void:
	var ascending := _series(900, 8.0, 1.0)
	var historical := TrendAnalysis.analyze(ascending, START + 550_000)
	var prefix: Array[Dictionary] = ascending.slice(0, 111)
	_expect(historical == TrendAnalysis.analyze(prefix, START + 550_000), "future trades changed a historical trend")
	_expect(historical.direction == "up" and historical.observed_seconds == 550,
		"an eligible partial lookback did not report actual coverage")
	var preceding := ascending.duplicate()
	for i in range(7):
		preceding.append({"ts": START + 4_000_000 + i * 5_000, "price": 5.0 + i * 0.01})
	var fresh_open := TrendAnalysis.analyze(preceding, START + 4_030_000)
	_expect(fresh_open.direction == "insufficient" and fresh_open.sample_count == 7
		and fresh_open.observed_seconds == 30, "pre-gap trades were included in a new session")
	var stale := TrendAnalysis.analyze(preceding, START + 4_500_000)
	_expect(stale.direction == "insufficient" and stale.anchor_ts == START + 4_030_000,
		"an old trade was reported as a current trend")
	var sparse: Array[Dictionary] = []
	for i in range(19):
		sparse.append({"ts": START + i * 50_000, "price": 100.0 + i})
	_expect(TrendAnalysis.analyze(sparse, START + 900_000).direction == "insufficient",
		"thin isolated ticks created a trend without robust buckets")


func _exercise_real_session(path: String) -> void:
	var file := FileAccess.open(path, FileAccess.READ)
	if file == null:
		failures.append("cannot open real tape " + path)
		return
	var fields := file.get_csv_line()
	var time_index := fields.find("ts")
	var price_index := fields.find("price")
	if time_index < 0 or price_index < 0:
		failures.append("real tape lacks ts/price columns " + path)
		return
	var trades: Array[Dictionary] = []
	while file.get_position() < file.get_length():
		var row := file.get_csv_line()
		if row.size() > maxi(time_index, price_index):
			var timestamp := int(row[time_index])
			if not trades.is_empty() and timestamp < int(trades.back().ts):
				failures.append("real tape is out of chronological order " + path)
				return
			trades.append({"ts": timestamp, "price": float(row[price_index])})
	if trades.is_empty():
		failures.append("no trades in real tape " + path)
		return
	var summary := {"up": 0, "down": 0, "range": 0, "insufficient": 0}
	for cutoff in range(int(trades.front().ts), int(trades.back().ts) + 1, 900_000):
		var trend := TrendAnalysis.analyze(trades, cutoff)
		_expect(trend.anchor_ts <= cutoff, path.get_file() + " used a future observation")
		_expect(trend.observed_seconds <= 900, path.get_file() + " read past its lookback")
		summary[trend.direction] += 1
		if trend.direction != "insufficient":
			_expect(trend.start_price > 0.0 and trend.end_price > 0.0 and is_finite(trend.change_pct),
				path.get_file() + " yielded invalid prices")
	_expect(summary.up + summary.down + summary.range > 0, "no usable trend windows in " + path)
	print("Observed trend ", path.get_file(), ": ", trades.size(), " records ", summary)


func _series(seconds: int, price: float, direction: float) -> Array[Dictionary]:
	var result: Array[Dictionary] = []
	for tick in range(0, seconds + 1, 5):
		result.append({"ts": START + tick * 1_000, "price": price * exp(direction * tick * 0.00004)})
	return result


func _expect(condition: bool, message: String) -> void:
	if not condition:
		failures.append(message)
