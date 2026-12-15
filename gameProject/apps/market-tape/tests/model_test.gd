extends SceneTree

const MarketModel := preload("res://data/market_model.gd")
const BASE := 1_790_000_000_000

var failures: Array[String] = []


func _initialize() -> void:
	_test_tape_order_and_corrections()
	_test_grid_and_profile()
	_test_profile_activity()
	_test_flow_attribution()
	_test_scenario()
	_test_anthropic_interval()
	_test_okx_spot_interval()
	_test_forecast_probabilities()
	if failures.is_empty():
		print("Market model passed: order, corrections, grid, profile, attribution, and scenario")
	else:
		for failure in failures:
			printerr(failure)
	quit(0 if failures.is_empty() else 1)


func _test_tape_order_and_corrections() -> void:
	var model := MarketModel.new()
	model.add_trade(_trade(BASE + 9_000, 103.0, 50.0, 1, "live", 800))
	for index in range(8, -1, -1):
		model.add_trade(_trade(BASE + index * 1_000, 99.0 + index, 15.0, 0, str(index)))
	model.add_trade(_trade(BASE + 10_000, 105.0, 13.0, 0, "next"))
	model.add_trade(_trade(BASE + 9_000, 102.0, 60.0, -1, "same-ms", 200))
	_expect(not model.add_trade(_trade(BASE + 9_000, 103.0, 50.0, 1, "live", 800)), "duplicate ID was accepted")
	_expect(not model.add_trade({"ts": BASE, "price": NAN, "size": 4}), "a NaN trade was accepted")

	var ordered := model.trades
	_expect(ordered.size() == 12, "incorrect number of retained trades")
	_expect(ordered[9].id == "same-ms" and ordered[10].id == "live", "sub-millisecond order was lost")
	_expect(model.bounds() == {"start_ts": BASE, "end_ts": BASE + 10_000}, "timestamps lost 64-bit precision")
	_expect(model.trade_at_or_before(BASE + 9_400).id == "live", "as-of lookup selected a future trade")
	_expect(model.trade_near(BASE + 9_800).id == "next", "nearest-trade lookup selected the wrong item")
	_expect(model.remove_trade("same-ms"), "remove did not find an existing trade")
	_expect(not model.remove_trade("same-ms"), "remove found a cancelled trade twice")
	_expect(model.add_trade(_trade(BASE + 9_000, 101.0, 60.0, -1, "same-ms", 300)), "correction could not reuse the old ID")
	_expect(model.trades[9].price == 101.0, "corrected trade landed in the wrong place")
	model.clear()
	_expect(model.bounds() == {"start_ts": 0, "end_ts": 0} and model.latest_quote.is_empty(), "clear left state behind")
	model.add_trade(_trade(BASE, 102.0, 1.0, 1, "newer").merged({"trade_id": "18446744073709551615"}))
	model.add_trade(_trade(BASE, 101.0, 1.0, 1, "older").merged({"trade_id": "9999999999999999999"}))
	_expect(model.latest_trade().id == "newer", "same-millisecond exchange IDs were ordered by arrival")
	_expect(model.remove_trade("older") and model.latest_trade().id == "newer", "exact removal lost the newest exchange trade")


func _test_grid_and_profile() -> void:
	var model := MarketModel.new()
	var six_hours := 21_600_000
	model.add_trade(_trade(BASE, 100.0, 40.0, 1, "a"))
	model.add_trade(_trade(BASE + six_hours, 100.0, 10.0, -1, "b"))
	model.add_trade(_trade(BASE + six_hours, 106.0, 30.0, -1, "c"))
	var frame := model.frame(BASE, BASE + six_hours, 8, 12)
	_expect(frame.count == 3 and frame.total_volume == 80.0, "frame totals have the wrong trade count or total shares")
	_expect(frame.buy == 40.0 and frame.sell == 40.0, "frame side totals are incorrect")
	_expect(frame.cells.size() == 3 and frame.flow.size() == 2 and frame.profile.size() == 2, "frame created dense empty cells or dropped activity")
	_expect(frame.min_price < 100.0 and frame.max_price > 106.0, "price edges exclude observations")
	_expect(frame.flow[1].price == 104.5, "time column does not preserve observed VWAP")
	_expect(frame.flow[1].column == 7 and frame.flow[1].last_ts == BASE + six_hours, "the latest endpoint was not included")
	var level: Dictionary = frame.profile[0]
	_expect(is_equal_approx(level.retained, 30.0), "the 6-hour profile did not halve the older observation")
	_expect(level.notional == 5_000.0, "profile gross notional is incorrect")
	model.add_trade(_trade(BASE + six_hours + 1, 110.0, 25.0, -1, "outside"))
	_expect(is_same(frame, model.frame(BASE, BASE + six_hours, 8, 12)), "an out-of-window event invalidated unchanged history")
	model.add_trade(_trade(BASE + six_hours - 1, 106.0, 25.0, -1, "late"))
	_expect(model.frame(BASE, BASE + six_hours, 8, 12).total_volume == 105.0, "an in-window correction did not invalidate stale history")
	var empty := model.frame(BASE + six_hours + 2, BASE + six_hours + 1_001)
	_expect(empty.count == 0 and empty.cells.is_empty(), "empty view returned activity")


func _test_profile_activity() -> void:
	var model := MarketModel.new()
	var anchor := BASE + 1_800_000
	var cutoff := anchor - 300_000
	model.add_trade(_trade(BASE, 100.0, 1.0, 1, "left"))
	model.add_trade(_trade(BASE + 1, 100.0, 2.0, -1, "previous"))
	model.add_trade(_trade(cutoff, 100.0, 3.0, 1, "boundary"))
	model.add_trade(_trade(cutoff + 1, 100.0, 4.0, 1, "recent"))
	model.add_quote({"ts": anchor - 10, "bid": 99.0, "ask": 100.0})
	model.add_trade(_trade(anchor - 1, 100.0, 6.0, 0, "inferred"))
	model.add_trade(_trade(anchor, 100.0, 5.0, -1, "endpoint"))
	model.add_trade(_trade(anchor + 100, 100.0, 50.0, 1, "after"))
	var frame := model.frame(BASE, anchor, 1, 1)
	var level: Dictionary = frame.profile[0]
	_expect(frame.count == 6 and level.notional == 2_100.0 and level.buy == 14.0,
		"the activity split changed legacy profile totals or attribution")
	_expect(level.previous_notional == 500.0 and level.recent_notional == 1_500.0,
		"overlap-free activity windows must use the actual trade timestamps, even in one grid cell")
	_expect(level.recent_buy_notional == 400.0 and level.recent_sell_notional == 500.0,
		"recent active notional must exclude directions inferred from quotes")
	_expect(frame.profile_activity == {"recent_ms": 300_000, "previous_ms": 1_500_000},
		"loaded full windows did not report their coverage")

	var short_view := model.frame(anchor - 120_000, anchor, 1, 1)
	_expect(short_view.profile_activity == {"recent_ms": 120_000, "previous_ms": 0}
		and short_view.profile[0].recent_notional == 1_100.0,
		"the short view reported unseen trades or coverage")
	var between := model.frame(BASE, anchor + 50, 1, 1)
	_expect(between.profile_activity.recent_ms == 299_950 and between.count == 6,
		"the historical view used a trade after its right edge to extend coverage")

	model.clear()
	model.add_trade(_trade(anchor - 60_000, 100.0, 1.0, 1, "loaded first"))
	model.add_trade(_trade(anchor, 100.0, 2.0, -1, "loaded last"))
	var partial := model.frame(BASE, anchor, 1, 1)
	_expect(partial.profile_activity == {"recent_ms": 60_000, "previous_ms": 0},
		"startup incorrectly counted unloaded history")
	model.add_trade(_trade(BASE - 60_000, 100.0, 8.0, 1, "older backfill outside view"))
	var loaded := model.frame(BASE, anchor, 1, 1)
	_expect(loaded.profile_activity == {"recent_ms": 300_000, "previous_ms": 1_500_000}
		and loaded.profile[0].recent_notional == 300.0,
		"older backfill did not update coverage or changed visible amounts")
	var empty := model.frame(anchor + 1, anchor + 100, 1, 1)
	_expect(empty.profile_activity == {"recent_ms": 0, "previous_ms": 0} and empty.profile.is_empty(),
		"an empty window appeared to have observed activity")


func _test_flow_attribution() -> void:
	var model := MarketModel.new()
	model.add_trade(_trade(BASE, 101.0, 21.0, 0, "first"))
	model.add_trade(_trade(BASE + 2_200, 99.0, 9.0, 1, "provided"))
	model.add_trade(_trade(BASE + 2_300, 101.0, 10.0, 0, "quote"))
	model.add_trade(_trade(BASE + 16_000, 102.0, 11.0, 0, "tick"))
	model.add_trade(_trade(BASE + 18_000, 102.0, 12.0, 0, "unchanged"))
	model.add_trade(_trade(BASE + 80_000, 101.0, 13.0, 0, "after gap"))
	model.add_quote({"ts": BASE + 2_000, "bid": 99.0, "ask": 101.0, "bid_size": 40, "ask_size": 50})
	model.add_quote({"ts": BASE + 4_000, "bid": 200.0, "ask": 201.0, "bid_size": 60, "ask_size": 50})
	model.add_quote({"ts": BASE + 100, "bid": 95.0, "ask": 96.0})
	var frame := model.frame(BASE, BASE + 90_000)
	_expect(frame.buy == 30.0 and frame.sell == 0.0, "contemporaneous quote, tick inference, or explicit side was incorrect")
	_expect(frame.inferred == 21.0 and frame.unknown == 46.0, "unknown classifications or inference accounting are incorrect")
	_expect(model.latest_quote.ts == BASE + 4_000, "out-of-order quote replaced the latest quote")
	var earlier := model.frame(BASE, BASE + 1_000)
	_expect(earlier.buy == 0.0 and earlier.unknown == 21.0, "future quote affected an earlier trade")

	model.clear()
	model.add_quote({"ts": BASE, "sub_ms": 200, "bid": 99.0, "ask": 101.0})
	model.add_quote({"ts": BASE, "sub_ms": 800, "bid": 102.0, "ask": 103.0})
	model.add_trade(_trade(BASE, 101.0, 0.1, 0, "fractional", 500))
	model.add_trade(_trade(BASE, 99.0, 0.2, -1, "explicit", 600))
	frame = model.frame(BASE - 300, BASE + 300)
	_expect(frame.buy == 0.1 and frame.sell == 0.2 and frame.unknown == 0.0,
		"fractional sizes or quote order within a millisecond were lost")

	model.clear()
	model.add_quote({"ts": BASE + 2_000, "bid": 99.0, "ask": 101.0, "inference_eligible": false})
	model.add_trade(_trade(BASE + 2_100, 101.0, 2.0, 0, "receipt time"))
	model.add_trade(_trade(BASE + 2_500, 102.0, 3.0, 0, "explicit neutral").merged({"infer_side": false}))
	frame = model.frame(BASE, BASE + 10_000)
	_expect(frame.unknown == 5.0 and frame.inferred == 0.0, "receipt-time quote or explicit neutral trade inferred a side")


func _test_scenario() -> void:
	var model := MarketModel.new()
	_expect(model.forecast().points.is_empty(), "scenario displayed without samples")
	for index in range(91):
		var price := 110.0 + 0.01 * index + 0.03 * sin(index * 0.15)
		model.add_trade(_trade(BASE + index * 2_000, price, 40.0 + index % 12, 1, str(index)))
	var anchor := model.latest_trade()
	var result := model.forecast(300, 20)
	_expect(result.points.size() == 21 and result.reason.is_empty(), "scenario did not start with sufficient data")
	_expect(result.points[0].ts == anchor.ts and result.points[0].mid == anchor.price, "scenario was not anchored to the actual last transaction")
	_expect(result.sample_count >= 8 and result.signal > 0.9, "scenario sample count or directional pressure is wrong")
	var last: Dictionary = result.points.back()
	_expect(last.ts == int(anchor.ts) + 300_000, "scenario did not reach its requested horizon")
	_expect(last.low < last.mid and last.mid < last.high and last.mid == anchor.price, "validated scenario did not use the latest-price center")
	_expect(result.interval_target == 0.8, "scenario coverage metadata does not match the calibrated goal")
	_expect(log(last.high / last.low) > log(result.points[1].high / result.points[1].low), "scenario envelope failed to widen with horizon")
	var long_path := model.forecast(900, 15, anchor.ts)
	_expect(long_path.points[1] == model.forecast(60, 1, anchor.ts).points.back(), "same target changed across display horizons")
	_expect(long_path.points[5] == last, "5-minute point changed inside the 15-minute curve")
	for index in range(1, long_path.points.size()):
		_expect(long_path.points[index].high > long_path.points[index - 1].high
			and long_path.points[index].low < long_path.points[index - 1].low, "calibrated envelope is not nested")
	var raw := model.forecast_uncalibrated(300, 1, anchor.ts)
	var raw_width: float = log(raw.points.back().high / raw.points.back().low)
	_expect(is_equal_approx(log(last.high / last.low) / raw_width, 1.2873274), "calibration did not apply the 5-minute factor")
	_expect(model.forecast_legacy(300, 1, anchor.ts).points.back().mid > anchor.price, "legacy comparator no longer reproduces directional drift")

	model.add_trade(_trade(BASE + 1_000_000, 80.0, 20.0, -1, "reopen"))
	model.add_quote({"ts": int(anchor.ts) + 1000, "bid": 1.0, "ask": 200.0, "bid_size": 20, "ask_size": 400})
	var historic := model.forecast(300, 20, anchor.ts)
	_expect(historic.points == result.points, "historical scenario used future trades or quotes")
	_expect(model.forecast().points.is_empty(), "scenario reused history across a long observation gap")
	_expect(model.forecast(300, 20, BASE + 2_000_000).points.is_empty(), "scenario accepted a stale historical view end")


func _test_anthropic_interval() -> void:
	var model := MarketModel.new()
	var start: int = MarketModel.ANTHROPIC_CALIBRATION_START_MS + 24 * 60 * 60_000 + 2_713
	var instrument: String = MarketModel.ANTHROPIC_INSTRUMENT
	for index in range(361):
		var timestamp: int = start + index * 5_000
		model.add_trade(_trade(timestamp, 100.0 * exp(index * 0.001 / 12.0), 1.0, 0, str(index)))
		if index == 60:
			var short := model.forecast(600, 24, timestamp, instrument)
			_expect(short.get("interval_lookback_min") == 5 and short.get("interval_test_count") == 670,
				"Anthropic model did not use the calibrated short interval when 30 minutes were unavailable")
			if not short.points.is_empty():
				var endpoint: Dictionary = short.points.back()
				var width: float = log(float(endpoint.high) / float(endpoint.mid))
				_expect(is_equal_approx(width, 1.5608426895 * sqrt(10.0) * 0.001),
					"Anthropic 10-minute short width diverged from the offline calibration")
	var last: Dictionary = model.latest_trade()
	var longest := model.forecast(900, 24, 0, instrument)
	_expect(longest.get("interval_lookback_min") == 30, "Anthropic model did not select the longer eligible sample")
	_expect(longest.points.size() == 25, "Anthropic scenario did not expose a 15-minute path")
	if longest.points.size() == 25:
		for horizon: int in MarketModel.OKX_INTERVAL_HORIZONS:
			var chosen := model.forecast(horizon, 1, last.ts, instrument)
			var endpoint: Dictionary = chosen.points.back()
			_expect(endpoint.ts == int(last.ts) + horizon * 1_000 and endpoint.mid == last.price,
				"Anthropic scenario did not preserve the latest-price baseline and horizon")
			_expect(endpoint == longest.points[roundi(float(horizon) * 24.0 / 900.0)],
				"Anthropic endpoint changed when selected through a different horizon")
		var end: Dictionary = longest.points.back()
		_expect(is_equal_approx(log(float(end.high) / float(end.mid)), 1.3263911300 * sqrt(15.0) * 0.001),
			"Anthropic 15-minute long width diverged from the offline calibration")
		for index in range(1, longest.points.size()):
			_expect(longest.points[index].high > longest.points[index - 1].high,
				"Anthropic scenario upper boundary did not widen with elapsed time")
	_expect(not model.forecast(900, 24).has("interval_lookback_min"), "contract-specific cache leaked into generic scenario")
	model.add_trade(_trade(int(last.ts) + 90_000, 110.0, 1.0, 0, "gap"))
	_expect(model.forecast(900, 24, 0, instrument).points.is_empty(),
		"Anthropic scenario incorrectly bridged a 90-second trade gap")
	_expect(model.forecast(900, 24, last.ts, instrument).points == longest.points,
		"historical Anthropic scenario changed after later observations arrived")


func _test_okx_spot_interval() -> void:
	var active: int = MarketModel.OKX_SPOT_INTERVAL_ACTIVE_MS
	var start: int = active - 34 * 60_000
	var model := MarketModel.new()
	var warmup := MarketModel.new()
	var prices: Array[float] = []
	for index in range(481):
		var price: float = 100.0 * exp(index * 0.000016 + sin(float(index) / 17.0) * 0.001)
		prices.append(price)
		var trade := _trade(start + index * 5_000, price, 1.0, 1, str(index))
		model.add_trade(trade)
		if index >= 360:
			warmup.add_trade(trade)
	var anchor: int = start + 480 * 5_000
	var variance := 0.0
	for index in range(480, 120, -12):
		var change: float = log(prices[index] / prices[index - 12])
		variance += change * change
	var minute_scale := sqrt(variance / 30.0)
	var records: Dictionary = {
		"BTC-USDT": [[300, 1.0954441311, 1.2165752107, 3017], [600, 1.0788352273, 1.1989891102, 1497],
			[900, 1.1047918379, 1.1545491834, 997]],
		"ETH-USDT": [[300, 1.0890407847, 1.1868298250, 2518], [600, 1.0866123695, 1.1696625577, 1248]],
	}
	for instrument: String in records:
		for profile: Array in records[instrument]:
			var horizon: int = profile[0]
			var result := model.forecast(horizon, 30, anchor, instrument)
			_expect(result.get("interval_source") == "okx_spot" and result.get("interval_test_count") == profile[3],
				"OKX spot did not publish the confirmed calibration for %s / %d" % [instrument, horizon])
			if result.points.is_empty():
				continue
			var generic: Dictionary = model.forecast(horizon, 1, anchor).points.back()
			var end: Dictionary = result.points.back()
			var generic_width: float = log(float(generic.high) / float(generic.mid))
			var minute_width: float = minute_scale * sqrt(horizon / 60.0) * float(profile[2])
			var expected: float = (generic_width * float(profile[1]) + minute_width) * 0.5
			_expect(end.mid == prices.back() and end.ts == anchor + horizon * 1_000
				and absf(log(float(end.high) / float(end.mid)) - expected) < 1e-12
				and absf(log(float(end.mid) / float(end.low)) - expected) < 1e-12,
				"OKX spot endpoint disagreed with the fixed out-of-sample blend")
			var previous: float = prices.back()
			for point: Dictionary in result.points:
				_expect(float(point.high) >= previous, "OKX spot path contracted with time")
				previous = float(point.high)
	for instrument: String in ["ETH-USDT", "ETC-USDT"]:
		_expect(model.forecast(900, 1, anchor, instrument).points == model.forecast(900, 1, anchor).points,
			"an unconfirmed 15-minute profile replaced the reference interval")
	_expect(not model.forecast(900, 1, active - 5_000, "BTC-USDT").has("interval_source"),
		"OKX spot recalibration appeared before all test periods were complete")
	_expect(warmup.forecast(900, 1, anchor, "BTC-USDT").points == warmup.forecast(900, 1, anchor).points,
		"OKX spot used the blend before 30 minutes of continuous trades")
	var original := model.forecast(900, 24, anchor, "BTC-USDT")
	model.add_trade(_trade(anchor + 1_000, 200.0, 1.0, -1, "future"))
	_expect(model.forecast(900, 24, anchor, "BTC-USDT").points == original.points,
		"OKX spot used trades later than the forecast anchor")
	_expect(MarketModel.forecast_max_age("BTC-USDT", 900, anchor) == 10_000
		and MarketModel.forecast_max_age("ETC-USDT", 900, anchor) == 90_000,
		"real-time staleness thresholds did not follow the validated profile")


func _test_forecast_probabilities() -> void:
	var model := MarketModel.new()
	var first: int = MarketModel.ANTHROPIC_PROBABILITY_CUTOFF_MS - 40 * 60_000
	for index in range(601):
		model.add_trade(_trade(first + index * 5_000, 100.0 + index * 0.001, 1.0, 0, str(index)))
	var volumes: Array[int] = [2165, 1070, 687]
	for index in MarketModel.OKX_INTERVAL_HORIZONS.size():
		var horizon: int = MarketModel.OKX_INTERVAL_HORIZONS[index]
		var result := model.forecast(horizon, 4, 0, MarketModel.ANTHROPIC_INSTRUMENT)
		var probabilities: Dictionary = result.get("direction_probabilities", {})
		_expect(probabilities.get("source") == "anthropic_archive" and probabilities.get("count") == volumes[index],
			"Anthropic scenario did not use the matching endpoint probability profile")
		if not probabilities.is_empty():
			_expect(is_equal_approx(probabilities.up + probabilities.down + probabilities.flat, 1.0),
				"Anthropic endpoint outcomes did not sum to probability one")
			_expect(is_equal_approx(probabilities.up, (float(probabilities.up_count) + 0.5) / (float(volumes[index]) + 1.5)),
				"Anthropic endpoint frequency did not use the frozen development counts")
	var early := model.forecast(600, 4, MarketModel.ANTHROPIC_PROBABILITY_CUTOFF_MS - 5_000,
		MarketModel.ANTHROPIC_INSTRUMENT)
	_expect(early.get("direction_probabilities", {}).is_empty(),
		"historical scenario leaked end frequencies from a later calibration period")
	var generic := model.forecast(600, 4)
	_expect(generic.get("direction_probabilities", {}).is_empty(),
		"non-Anthropic scenario inherited the Anthropic probability profile")


func _trade(timestamp: int, price: float, volume: float, side: int, id: String, fraction: int = 0) -> Dictionary:
	return {"ts": timestamp, "price": price, "size": volume, "side": side, "id": id, "sub_ms": fraction}


func _expect(condition: bool, failure: String) -> void:
	if not condition:
		failures.append(failure)
