extends RefCounted

const DirectionFrequency := preload("res://data/direction_frequency.gd")
const QUOTE_MAX_AGE_MS := 2_000
const TICK_MAX_AGE_MS := 15_000
const PROFILE_HALF_LIFE_MS := 21_600_000.0
const PROFILE_RECENT_MS := 300_000
const PROFILE_PREVIOUS_MS := 1_500_000
const FORECAST_LOOKBACK_MS := 360_000
const FORECAST_RESET_GAP_MS := 45_000
const FORECAST_BUCKET_MS := 5_000
const FORECAST_REFERENCE_MS := 8_000
const FORECAST_SCALE_PERIODS := 4
const FORECAST_REFERENCE_WEIGHT := 0.5
const FORECAST_COVERAGE_TARGET := 0.8
# IVE and WDC development sessions. See validation/REPORT.md.
const FORECAST_CALIBRATION_SECONDS := [60.0, 300.0, 900.0]
const FORECAST_CALIBRATION_FACTORS := [1.4056775, 1.2873274, 1.2962815]
const ANTHROPIC_INSTRUMENT := "ANTHROPIC-USDT-SWAP"
const ANTHROPIC_CALIBRATION_START_MS := 1_795_190_400_000
const OKX_MAX_SAMPLE_AGE_MS := 10_000
const OKX_VARIANCE_FLOOR := 0.0002 * 0.0002 / 15.0
const OKX_INTERVAL_HORIZONS := [300, 600, 900]
const OKX_SPOT_INTERVAL_ACTIVE_MS := 1_796_572_800_000
const OKX_SPOT_INTERVAL_LOOKBACK := 30
# Spot profiles verified against the previous band. See validation/REPORT_CRYPTO.md.
const OKX_SPOT_INTERVALS := {
	"BTC-USDT": {
		"generic_factors": [1.0954441311, 1.0788352273, 1.1047918379],
		"minute_factors": [1.2165752107, 1.1989891102, 1.1545491834],
		"coverage": [2372.0 / 3017.0, 1173.0 / 1497.0, 773.0 / 997.0],
		"tests": [3017, 1497, 997],
	},
	"ETH-USDT": {
		"generic_factors": [1.0890407847, 1.0866123695, 0.0],
		"minute_factors": [1.1868298250, 1.1696625577, 0.0],
		"coverage": [1998.0 / 2518.0, 992.0 / 1248.0, 0.0],
		"tests": [2518, 1248, 0],
	},
}
const ANTHROPIC_PROBABILITY_CUTOFF_MS := 1_796_140_800_000
# Up, down and flat counts on the Nov 21–Dec 1 development sessions.
const ANTHROPIC_DIRECTION_COUNTS := [[1064, 1061, 40], [552, 508, 10], [357, 322, 8]]
# Post-conversion OKX trades. See validation/REPORT_ANTHROPIC.md.
const ANTHROPIC_INTERVALS := [
	{"minutes": 30, "factors": [1.3021260149, 1.2969266539, 1.3263911300],
		"coverage": [0.8163, 0.8266, 0.8604], "tests": [1192, 594, 394]},
	{"minutes": 5, "factors": [1.5385254920, 1.5608426895, 1.6563222145],
		"coverage": [0.8040, 0.8104, 0.8379], "tests": [1347, 670, 438]},
]
const LOG_TWO := 0.6931471805599453
const EMPTY_PRICE_RANGE := Vector2(0.0, 1.0)

enum ForecastMode { CALIBRATED, NEUTRAL_RAW, REVERSION, LEGACY }
enum Metric {
	VOLUME, BUY, SELL, UNKNOWN, NOTIONAL, RETAINED, INFERRED,
	COUNT, LIVE_COUNT, FIRST_TS, LAST_TS, WIDTH,
}
enum Activity { RECENT, RECENT_BUY, RECENT_SELL, PREVIOUS, WIDTH }

var trades: Array[Dictionary]:
	get:
		_flush_trades()
		return _trades

var latest_quote: Dictionary:
	get:
		return _quotes.back() if not _quotes.is_empty() else {}

var _trades: Array[Dictionary] = []
var _pending_trades: Array[Dictionary] = []
var _trades_by_id: Dictionary = {}
var _quotes: Array[Dictionary] = []
var _ordinal := 0
var _revision := 0
var _direction_epoch := 0
var _direction_frequency := DirectionFrequency.new()
var _frame_key: Array = []
var _frame: Dictionary = {}
var _forecast_key: Array = []
var _forecast: Dictionary = {}


func clear() -> void:
	_trades = []
	_pending_trades.clear()
	_trades_by_id.clear()
	_quotes.clear()
	_ordinal = 0
	_revision += 1
	_direction_epoch += 1
	_frame_key.clear()
	_frame = {}
	_forecast = {}


func add_trade(record: Dictionary) -> bool:
	var raw_time: Variant = record.get("ts")
	var raw_price: Variant = record.get("price")
	var raw_size: Variant = record.get("size")
	if not _finite_number(raw_time) or not _finite_number(raw_price) or not _finite_number(raw_size):
		return false
	var timestamp := int(raw_time)
	var price := float(raw_price)
	var volume := float(raw_size)
	if timestamp <= 0 or price <= 0.0 or volume <= 0.0 or not is_finite(price * volume):
		return false

	var id := str(record.get("id", ""))
	if not id.is_empty() and _trades_by_id.has(id):
		return false

	var trade := record.duplicate()
	trade["id"] = id
	trade["ts"] = timestamp
	trade["sub_ms"] = _fractional_time(record)
	trade["price"] = price
	trade["size"] = volume
	var raw_side: Variant = record.get("side", 0)
	trade["side"] = clampi(int(raw_side), -1, 1) if _finite_number(raw_side) else 0
	trade["_sequence"] = _execution_sequence(record)
	trade["_ordinal"] = _ordinal
	trade.make_read_only()
	_ordinal += 1
	_revision += 1
	_invalidate_frame(timestamp, TICK_MAX_AGE_MS)

	if not id.is_empty():
		_trades_by_id[id] = trade
	if _trades.is_empty() or not _event_precedes(trade, _trades.back()):
		_trades.append(trade)
	else:
		_direction_epoch += 1
		_pending_trades.append(trade)
	return true


func remove_trade(id: String) -> bool:
	if not _trades_by_id.has(id):
		return false
	_flush_trades()
	var trade: Dictionary = _trades_by_id[id]
	_trades.remove_at(_lower_bound(_trades, trade.ts, trade.sub_ms, trade._ordinal, trade._sequence))
	_trades_by_id.erase(id)
	_revision += 1
	_direction_epoch += 1
	_invalidate_frame(trade.ts, TICK_MAX_AGE_MS)
	return true


func add_quote(record: Dictionary) -> bool:
	var raw_time: Variant = record.get("ts")
	var raw_bid: Variant = record.get("bid")
	var raw_ask: Variant = record.get("ask")
	if not _finite_number(raw_time) or not _finite_number(raw_bid) or not _finite_number(raw_ask):
		return false
	var timestamp := int(raw_time)
	var bid := float(raw_bid)
	var ask := float(raw_ask)
	if timestamp <= 0 or bid < 0.0 or ask < 0.0:
		return false

	var quote := record.duplicate()
	quote["ts"] = timestamp
	quote["sub_ms"] = _fractional_time(record)
	quote["bid"] = bid
	quote["ask"] = ask
	var bid_size: Variant = record.get("bid_size")
	var ask_size: Variant = record.get("ask_size")
	quote["bid_size"] = maxf(0.0, float(bid_size)) if _finite_number(bid_size) else 0.0
	quote["ask_size"] = maxf(0.0, float(ask_size)) if _finite_number(ask_size) else 0.0
	quote["_ordinal"] = _ordinal
	quote.make_read_only()
	_ordinal += 1
	_revision += 1
	_invalidate_frame(timestamp, QUOTE_MAX_AGE_MS)
	if _quotes.is_empty() or not _event_precedes(quote, _quotes.back()):
		_quotes.append(quote)
	else:
		_quotes.insert(_lower_bound(_quotes, timestamp, quote.sub_ms, quote._ordinal), quote)
	return true


func bounds() -> Dictionary:
	_flush_trades()
	if _trades.is_empty():
		return {"start_ts": 0, "end_ts": 0}
	return {"start_ts": _trades.front().ts, "end_ts": _trades.back().ts}


func latest_trade() -> Dictionary:
	_flush_trades()
	return _trades.back() if not _trades.is_empty() else {}


func trade_at_or_before(timestamp: int) -> Dictionary:
	_flush_trades()
	var index := _lower_bound(_trades, timestamp + 1) - 1
	return _trades[index] if index >= 0 else {}


func trade_near(timestamp: int) -> Dictionary:
	_flush_trades()
	if _trades.is_empty():
		return {}
	var after := _lower_bound(_trades, timestamp + 1)
	if after == _trades.size():
		return _trades.back()
	if after == 0 or int(_trades[after].ts) - timestamp < timestamp - int(_trades[after - 1].ts):
		return _trades[after]
	return _trades[after - 1]


func frame(start_ts: int, end_ts: int, columns: int = 180, rows: int = 54) -> Dictionary:
	_flush_trades()
	columns = clampi(columns, 1, 1_200)
	rows = clampi(rows, 1, 240)
	end_ts = maxi(start_ts + 1, end_ts)

	var recent_start := end_ts - PROFILE_RECENT_MS
	var previous_start := recent_start - PROFILE_PREVIOUS_MS
	var loaded_start := int(_trades.front().ts) if not _trades.is_empty() else end_ts
	var activity_start := clampi(loaded_start, maxi(start_ts, previous_start), end_ts)
	var key := [start_ts, end_ts, columns, rows, activity_start]
	if _frame_key == key:
		return _frame

	var first := _lower_bound(_trades, start_ts)
	var past_last := _lower_bound(_trades, end_ts + 1)
	var price_range := _price_range(first, past_last)
	var price_step := float(price_range.y - price_range.x) / rows
	var time_step := float(end_ts - start_ts) / columns
	# Accumulate trades by time and price once. Derive the marginals from those
	# same cells so every layer uses the same observed volumes and boundaries.
	var cell_metrics := PackedFloat64Array()
	cell_metrics.resize(columns * rows * Metric.WIDTH)
	# Exact trade timestamps split the windows even when a time cell straddles their boundary.
	var activity := PackedFloat64Array()
	activity.resize(rows * Activity.WIDTH)
	var quote_index := _lower_bound(_quotes, start_ts) - 1
	for index in range(first, past_last):
		var trade := _trades[index]
		quote_index = _advance_quote_index(quote_index, trade)
		var side := _effective_side(index, quote_index)
		var timestamp := int(trade.ts)
		var price := float(trade.price)
		var volume := float(trade.size)
		var notional := price * volume
		var column := mini(columns - 1, floori((timestamp - start_ts) / time_step))
		var row := clampi(floori((price - price_range.x) / price_step), 0, rows - 1)
		var offset := (column * rows + row) * Metric.WIDTH

		if side == 1:
			cell_metrics[offset + Metric.BUY] += volume
		elif side == -1:
			cell_metrics[offset + Metric.SELL] += volume
		else:
			cell_metrics[offset + Metric.UNKNOWN] += volume
		if side != 0 and int(trade.side) == 0:
			cell_metrics[offset + Metric.INFERRED] += volume
		if trade.get("source", "") == "live":
			cell_metrics[offset + Metric.LIVE_COUNT] += 1
		if cell_metrics[offset + Metric.COUNT] == 0:
			cell_metrics[offset + Metric.FIRST_TS] = timestamp
		cell_metrics[offset + Metric.COUNT] += 1
		cell_metrics[offset + Metric.LAST_TS] = timestamp
		cell_metrics[offset + Metric.VOLUME] += volume
		cell_metrics[offset + Metric.NOTIONAL] += notional
		cell_metrics[offset + Metric.RETAINED] += volume * exp(-LOG_TWO * (end_ts - timestamp) / PROFILE_HALF_LIFE_MS)
		var activity_offset := row * Activity.WIDTH
		if timestamp > recent_start:
			activity[activity_offset + Activity.RECENT] += notional
			# Only the original side label enters this split. The existing profile still includes inferred sides.
			if trade.side == 1:
				activity[activity_offset + Activity.RECENT_BUY] += notional
			elif trade.side == -1:
				activity[activity_offset + Activity.RECENT_SELL] += notional
		elif timestamp > previous_start:
			activity[activity_offset + Activity.PREVIOUS] += notional

	var chart_cells: Array[Dictionary] = []
	var chart_flow: Array[Dictionary] = []
	var profile: Array[Dictionary] = []
	var column_metrics := PackedFloat64Array()
	column_metrics.resize(columns * Metric.WIDTH)
	var row_metrics := PackedFloat64Array()
	row_metrics.resize(rows * Metric.WIDTH)
	var total_metrics := PackedFloat64Array()
	total_metrics.resize(Metric.WIDTH)
	var max_cell_volume := 0.0
	for column in range(columns):
		for row in range(rows):
			var offset := (column * rows + row) * Metric.WIDTH
			if cell_metrics[offset + Metric.COUNT] == 0:
				continue
			var cell := _bucket_values(cell_metrics, offset)
			cell["column"] = column
			cell["row"] = row
			cell["ts"] = start_ts + roundi((column + 0.5) * time_step)
			cell["price"] = price_range.x + (row + 0.5) * price_step
			max_cell_volume = maxf(max_cell_volume, cell.volume)
			chart_cells.append(cell)
			_roll_up(column_metrics, column * Metric.WIDTH, cell_metrics, offset)
			_roll_up(row_metrics, row * Metric.WIDTH, cell_metrics, offset)

	for column in range(columns):
		var offset := column * Metric.WIDTH
		if column_metrics[offset + Metric.COUNT] == 0:
			continue
		var flow := _bucket_values(column_metrics, offset)
		flow["column"] = column
		flow["ts"] = int(flow.first_ts) + roundi(float(int(flow.last_ts) - int(flow.first_ts)) * 0.5)
		flow["price"] = flow.notional / flow.volume
		chart_flow.append(flow)
		_roll_up(total_metrics, 0, column_metrics, offset)

	var max_profile_retained := 0.0
	var max_profile_volume := 0.0
	for row in range(rows):
		var offset := row * Metric.WIDTH
		if row_metrics[offset + Metric.COUNT] == 0:
			continue
		var level := _bucket_values(row_metrics, offset)
		level["row"] = row
		level["price"] = price_range.x + (row + 0.5) * price_step
		var activity_offset := row * Activity.WIDTH
		level["recent_notional"] = activity[activity_offset + Activity.RECENT]
		level["recent_buy_notional"] = activity[activity_offset + Activity.RECENT_BUY]
		level["recent_sell_notional"] = activity[activity_offset + Activity.RECENT_SELL]
		level["previous_notional"] = activity[activity_offset + Activity.PREVIOUS]
		max_profile_retained = maxf(max_profile_retained, level.retained)
		max_profile_volume = maxf(max_profile_volume, level.volume)
		profile.append(level)

	var totals := _bucket_values(total_metrics, 0)
	# Loaded trade extent, clipped to the view and to the last trade known at its right edge.
	var activity_end := int(_trades[past_last - 1].ts) if past_last > first else activity_start
	_frame_key = key
	_frame = {
		"start_ts": start_ts, "end_ts": end_ts,
		"min_price": price_range.x, "max_price": price_range.y, "price_step": price_step,
		"columns": columns, "rows": rows,
		"cells": chart_cells, "flow": chart_flow, "profile": profile,
		"max_cell_volume": max_cell_volume, "max_profile_retained": max_profile_retained,
		"max_profile_volume": max_profile_volume, "total_volume": totals.volume,
		"profile_activity": {
			"recent_ms": maxi(0, activity_end - maxi(activity_start, recent_start)),
			"previous_ms": maxi(0, mini(activity_end, recent_start) - activity_start),
		},
		"buy": totals.buy, "sell": totals.sell, "unknown": totals.unknown,
		"inferred": totals.inferred, "notional": totals.notional, "count": totals.count,
		"live_count": totals.live_count,
	}
	return _frame


func forecast(horizon_seconds: int = 300, steps: int = 20, anchor_ts: int = 0,
		instrument: String = "") -> Dictionary:
	_flush_trades()
	horizon_seconds = clampi(horizon_seconds, 1, 1_800)
	steps = clampi(steps, 1, mini(horizon_seconds, 120))
	var key := [_revision, horizon_seconds, steps, anchor_ts, instrument]
	if _forecast_key == key:
		return _forecast

	_forecast_key = key
	if instrument == ANTHROPIC_INSTRUMENT and horizon_seconds in OKX_INTERVAL_HORIZONS:
		_forecast = _build_anthropic_interval(horizon_seconds, steps, anchor_ts)
	else:
		_forecast = _build_forecast(horizon_seconds, steps, anchor_ts, ForecastMode.CALIBRATED,
			_spot_interval(instrument, horizon_seconds))
	if not _forecast.points.is_empty():
		_forecast["direction_probabilities"] = _forecast_probabilities(horizon_seconds, _forecast.anchor_ts, instrument)
	return _forecast


static func _spot_interval(instrument: String, horizon: int) -> Dictionary:
	var endpoint: int = OKX_INTERVAL_HORIZONS.find(horizon)
	if endpoint < 0:
		return {}
	var profile: Dictionary = OKX_SPOT_INTERVALS.get(instrument, {})
	return profile if not profile.is_empty() and float(profile.minute_factors[endpoint]) > 0.0 else {}


static func forecast_max_age(instrument: String, horizon: int, timestamp: int) -> int:
	if instrument == ANTHROPIC_INSTRUMENT and horizon in OKX_INTERVAL_HORIZONS:
		return OKX_MAX_SAMPLE_AGE_MS
	if timestamp >= OKX_SPOT_INTERVAL_ACTIVE_MS and not _spot_interval(instrument, horizon).is_empty():
		return OKX_MAX_SAMPLE_AGE_MS
	return 90_000


func _forecast_probabilities(horizon: int, anchor: int, instrument: String) -> Dictionary:
	var profile: int = OKX_INTERVAL_HORIZONS.find(horizon)
	if instrument == ANTHROPIC_INSTRUMENT and profile >= 0 and anchor >= ANTHROPIC_PROBABILITY_CUTOFF_MS:
		var counts: Array = ANTHROPIC_DIRECTION_COUNTS[profile]
		var probabilities: Dictionary = DirectionFrequency.from_counts(counts[0], counts[1], counts[2])
		probabilities["source"] = "anthropic_archive"
		return probabilities
	return _direction_frequency.estimate(_trades, anchor, horizon, _direction_epoch)


func _build_anthropic_interval(horizon: int, steps: int, requested_anchor: int) -> Dictionary:
	var last: int = _trades.size() - 1 if requested_anchor == 0 else _lower_bound(_trades, requested_anchor + 1) - 1
	if last < 0:
		return {"points": [], "reason": "等待逐笔成交"}
	var anchor: Dictionary = _trades[last]
	var timestamp: int = anchor.ts
	if requested_anchor - timestamp > OKX_MAX_SAMPLE_AGE_MS:
		return {"points": [], "reason": "近期成交已过时"}
	if timestamp < ANTHROPIC_CALIBRATION_START_MS:
		return {"points": [], "reason": "校准区间适用于转换后的行情"}
	var endpoint: int = OKX_INTERVAL_HORIZONS.find(horizon)
	for profile: Dictionary in ANTHROPIC_INTERVALS:
		var variance: float = _okx_minute_variance(last, profile.minutes, ANTHROPIC_CALIBRATION_START_MS)
		if variance < 0.0:
			continue
		var price: float = anchor.price
		var points: Array[Dictionary] = [{"ts": timestamp, "mid": price, "low": price, "high": price}]
		for step in range(1, steps + 1):
			var seconds: float = float(horizon) * step / steps
			var width: float = sqrt(variance) * _okx_width(seconds, profile.factors)
			points.append({"ts": timestamp + roundi(seconds * 1_000.0), "mid": price,
				"low": price * exp(-width), "high": price * exp(width)})
		return {"points": points, "reason": "", "anchor_ts": timestamp, "anchor_price": price,
			"interval_target": FORECAST_COVERAGE_TARGET, "interval_test_coverage": profile.coverage[endpoint],
			"interval_test_count": profile.tests[endpoint], "interval_lookback_min": profile.minutes,
			"coverage_seconds": float(profile.minutes) * 60.0, "sample_count": profile.minutes}
	return {"points": [], "reason": "需要至少 5 分钟连续成交"}


func _okx_minute_variance(last: int, minutes: int, first_sample_ms: int) -> float:
	var timestamp: int = _trades[last].ts
	var newest_log: float = log(float(_trades[last].price))
	var squared_sum := 0.0
	var earlier := last
	for minute in range(1, minutes + 1):
		var cutoff: int = timestamp - minute * 60_000
		if cutoff < first_sample_ms:
			return -1.0
		earlier = _lower_bound(_trades, cutoff + 1) - 1
		if earlier < 0 or cutoff - int(_trades[earlier].ts) > OKX_MAX_SAMPLE_AGE_MS:
			return -1.0
		var earlier_log: float = log(float(_trades[earlier].price))
		var change: float = newest_log - earlier_log
		squared_sum += change * change
		newest_log = earlier_log
	for index in range(earlier + 1, last + 1):
		if int(_trades[index].ts) - int(_trades[index - 1].ts) > FORECAST_RESET_GAP_MS:
			return -1.0
	return maxf(OKX_VARIANCE_FLOOR, squared_sum / minutes)


func _okx_width(seconds: float, factors: Array) -> float:
	var requested: float = sqrt(seconds / 60.0)
	var before := 0.0
	var previous_width := 0.0
	for index in OKX_INTERVAL_HORIZONS.size():
		var factor := float(factors[index])
		if factor <= 0.0:
			continue
		var root: float = sqrt(float(OKX_INTERVAL_HORIZONS[index]) / 60.0)
		var width: float = factor * root
		if requested <= root:
			return lerpf(previous_width, width, inverse_lerp(before, root, requested))
		before = root
		previous_width = width
	return previous_width


func forecast_legacy(horizon_seconds: int, steps: int, anchor_ts: int) -> Dictionary:
	_flush_trades()
	return _build_forecast(horizon_seconds, steps, anchor_ts, ForecastMode.LEGACY)


func forecast_candidate(horizon_seconds: int, steps: int, anchor_ts: int) -> Dictionary:
	_flush_trades()
	return _build_forecast(horizon_seconds, steps, anchor_ts, ForecastMode.REVERSION)


func forecast_uncalibrated(horizon_seconds: int, steps: int, anchor_ts: int) -> Dictionary:
	_flush_trades()
	return _build_forecast(horizon_seconds, steps, anchor_ts, ForecastMode.NEUTRAL_RAW)


func _build_forecast(horizon_seconds: int, steps: int, requested_anchor: int, mode: ForecastMode,
		spot_interval: Dictionary = {}) -> Dictionary:
	var result := {
		"points": [], "reason": "", "signal": 0.0, "sample_count": 0,
		"anchor_ts": 0, "anchor_price": 0.0, "coverage_seconds": 0.0,
	}
	var last := _trades.size() - 1
	if requested_anchor > 0:
		last = _lower_bound(_trades, requested_anchor + 1) - 1
	if last < 0:
		result.reason = "等待逐笔成交"
		return result

	var anchor := _trades[last]
	var anchor_ts := int(anchor.ts)
	var anchor_price := float(anchor.price)
	result.anchor_ts = anchor_ts
	result.anchor_price = anchor_price
	if requested_anchor - anchor_ts > FORECAST_RESET_GAP_MS:
		result.reason = "观察时点附近缺少成交"
		return result

	var first := _lower_bound(_trades, anchor_ts - FORECAST_LOOKBACK_MS)
	for index in range(last, first, -1):
		if int(_trades[index].ts) - int(_trades[index - 1].ts) > FORECAST_RESET_GAP_MS:
			first = index
			break
	var first_ts := int(_trades[first].ts)
	result.coverage_seconds = float(anchor_ts - first_ts) / 1_000.0
	if last - first + 1 < 16 or anchor_ts - first_ts < 45_000:
		result.reason = "连续成交样本不足"
		return result

	var buckets: Array[Dictionary] = []
	var current_index := -1
	var quote_index := _lower_bound(_quotes, first_ts) - 1
	var weighted_flow := 0.0
	var weighted_volume := 0.0
	var reference_notional := 0.0
	var reference_volume := 0.0
	var reference_count := 0
	for index in range(first, last + 1):
		var trade := _trades[index]
		var timestamp := int(trade.ts)
		@warning_ignore("integer_division")
		var bucket_index := (timestamp - first_ts) / FORECAST_BUCKET_MS
		if bucket_index != current_index:
			buckets.append({"index": bucket_index, "time": timestamp, "notional": 0.0, "volume": 0.0})
			current_index = bucket_index
		var bucket: Dictionary = buckets.back()
		var volume := float(trade.size)
		bucket.notional += float(trade.price) * volume
		bucket.volume += volume
		bucket.time = timestamp
		if mode == ForecastMode.REVERSION and timestamp >= anchor_ts - FORECAST_REFERENCE_MS:
			reference_notional += float(trade.price) * volume
			reference_volume += volume
			reference_count += 1

		quote_index = _advance_quote_index(quote_index, trade)
		var side := _effective_side(index, quote_index)
		var directional_weight := 1.0 if int(trade.side) != 0 else 0.5
		var age_weight := exp(-LOG_TWO * (anchor_ts - timestamp) / 45_000.0)
		weighted_volume += volume * age_weight
		weighted_flow += side * directional_weight * volume * age_weight

	var weighted_drift := 0.0
	var weighted_squared_return := 0.0
	var weight_total := 0.0
	var samples := 0
	for index in range(1, buckets.size()):
		var previous := buckets[index - 1]
		var current := buckets[index]
		var periods_apart := int(current.index) - int(previous.index)
		if periods_apart > 3:
			continue
		var previous_vwap := float(previous.notional) / float(previous.volume)
		var current_vwap := float(current.notional) / float(current.volume)
		var difference := log(current_vwap) - log(previous_vwap)
		var weight := exp(-LOG_TWO * (anchor_ts - int(current.time)) / 75_000.0)
		weighted_drift += weight * difference / periods_apart
		weighted_squared_return += weight * difference * difference / periods_apart
		weight_total += weight
		samples += 1
	result.sample_count = samples
	if samples < 8:
		result.reason = "有效成交时间桶不足"
		return result

	var signal_value := weighted_flow / weighted_volume
	var sigma := maxf(0.00006, sqrt(weighted_squared_return / weight_total))
	if mode != ForecastMode.LEGACY:
		sigma = _stable_forecast_scale(buckets, anchor_ts, sigma)
	var trade_sigma: float = sigma
	if quote_index >= 0:
		var quote := _quotes[quote_index]
		if _usable_quote(quote, anchor_ts):
			var liquidity := float(quote.bid_size) + float(quote.ask_size)
			if liquidity > 0.0:
				var quote_imbalance := (float(quote.bid_size) - float(quote.ask_size)) / liquidity
				signal_value = 0.85 * signal_value + 0.15 * quote_imbalance
			var relative_half_spread := (float(quote.ask) - float(quote.bid)) / (2.0 * anchor_price)
			sigma = maxf(sigma, minf(0.02, relative_half_spread))

	var drift_per_bucket := 0.0
	if mode == ForecastMode.LEGACY:
		drift_per_bucket = clampf(0.35 * weighted_drift / weight_total + 0.30 * signal_value * sigma,
			-0.55 * sigma, 0.55 * sigma)
	var reference_shift := 0.0
	if reference_count >= 4:
		var reference_price := reference_notional / reference_volume
		reference_shift = clampf(log(reference_price / anchor_price), -2.0 * sigma, 2.0 * sigma)
	var minute_sigma := 0.0
	var generic_factors: Array[float] = []
	if not spot_interval.is_empty() and anchor_ts >= OKX_SPOT_INTERVAL_ACTIVE_MS \
			and requested_anchor - anchor_ts <= OKX_MAX_SAMPLE_AGE_MS:
		var variance: float = _okx_minute_variance(last, OKX_SPOT_INTERVAL_LOOKBACK, 0)
		if variance > 0.0:
			minute_sigma = sqrt(variance)
			for index in OKX_INTERVAL_HORIZONS.size():
				var horizon := float(OKX_INTERVAL_HORIZONS[index])
				var generic_width := sqrt(1_000.0 / FORECAST_BUCKET_MS) * _calibrated_forecast_width(horizon)
				generic_factors.append(float(spot_interval.generic_factors[index]) * generic_width / sqrt(horizon / 60.0))
	var points: Array[Dictionary] = [{
		"ts": anchor_ts, "mid": anchor_price, "low": anchor_price, "high": anchor_price,
	}]
	var drift_decay_seconds := 90.0
	for step in range(1, steps + 1):
		var seconds := float(horizon_seconds) * step / steps
		var periods := seconds * 1_000.0 / FORECAST_BUCKET_MS
		var log_shift := 0.0
		var spread := sigma * sqrt(periods)
		match mode:
			ForecastMode.LEGACY:
				log_shift = drift_per_bucket * (drift_decay_seconds * 1_000.0 / FORECAST_BUCKET_MS)
				log_shift *= 1.0 - exp(-seconds / drift_decay_seconds)
				spread *= 1.28
			ForecastMode.REVERSION:
				log_shift = FORECAST_REFERENCE_WEIGHT * reference_shift * (1.0 - exp(-seconds / 15.0))
			ForecastMode.CALIBRATED:
				spread = sigma * sqrt(1_000.0 / FORECAST_BUCKET_MS) * _calibrated_forecast_width(seconds)
				if minute_sigma > 0.0:
					var short_width: float = trade_sigma * _okx_width(seconds, generic_factors)
					var long_width: float = minute_sigma * _okx_width(seconds, spot_interval.minute_factors)
					spread = (short_width + long_width) * 0.5
		points.append({
			"ts": anchor_ts + roundi(seconds * 1_000.0),
			"mid": anchor_price * exp(log_shift),
			"low": anchor_price * exp(log_shift - spread),
			"high": anchor_price * exp(log_shift + spread),
		})
	result.points = points
	result.signal = signal_value
	if mode == ForecastMode.CALIBRATED:
		result.interval_target = FORECAST_COVERAGE_TARGET
	if minute_sigma > 0.0:
		var endpoint: int = OKX_INTERVAL_HORIZONS.find(horizon_seconds)
		result["interval_source"] = "okx_spot"
		result["interval_lookback_min"] = OKX_SPOT_INTERVAL_LOOKBACK
		result["interval_test_coverage"] = spot_interval.coverage[endpoint]
		result["interval_test_count"] = spot_interval.tests[endpoint]
	return result


func _calibrated_forecast_width(seconds: float) -> float:
	var requested := sqrt(seconds)
	var previous_root := 0.0
	var previous_width := 0.0
	for index in FORECAST_CALIBRATION_SECONDS.size():
		var root := sqrt(FORECAST_CALIBRATION_SECONDS[index])
		var width := root * float(FORECAST_CALIBRATION_FACTORS[index])
		if requested <= root:
			return lerpf(previous_width, width, inverse_lerp(previous_root, root, requested))
		previous_root = root
		previous_width = width
	return previous_width * requested / previous_root


func _stable_forecast_scale(buckets: Array[Dictionary], anchor_ts: int, short_scale: float) -> float:
	var weighted_square := 0.0
	var total_weight := 0.0
	var pairs := 0
	var previous := -1
	for current in range(1, buckets.size()):
		var bucket: Dictionary = buckets[current]
		var before: int = int(bucket.index) - FORECAST_SCALE_PERIODS
		while previous + 1 < current and int(buckets[previous + 1].index) <= before:
			previous += 1
		if previous < 0 or int(buckets[previous].index) != before:
			continue
		var earlier: Dictionary = buckets[previous]
		var difference := log(float(bucket.notional) / float(bucket.volume)) \
			- log(float(earlier.notional) / float(earlier.volume))
		var weight := exp(-LOG_TWO * (anchor_ts - int(bucket.time)) / 90_000.0)
		weighted_square += weight * difference * difference / FORECAST_SCALE_PERIODS
		total_weight += weight
		pairs += 1
	if pairs < 8:
		return short_scale
	var long_variance := weighted_square / total_weight
	return maxf(0.00006, sqrt(0.4 * short_scale * short_scale + 0.6 * long_variance))


func _price_range(first: int, past_last: int) -> Vector2:
	if first >= past_last:
		return EMPTY_PRICE_RANGE
	var minimum := float(_trades[first].price)
	var maximum := minimum
	for index in range(first + 1, past_last):
		var price := float(_trades[index].price)
		minimum = minf(minimum, price)
		maximum = maxf(maximum, price)
	var padding := maxf((maximum - minimum) * 0.08, maxf(maximum * 0.0002, 0.0001))
	return Vector2(maxf(0.0, minimum - padding), maximum + padding)


func _invalidate_frame(timestamp: int, preceding_ms: int) -> void:
	if not _frame_key.is_empty() and timestamp >= int(_frame.start_ts) - preceding_ms and timestamp <= int(_frame.end_ts):
		_frame_key.clear()


static func _bucket_values(metrics: PackedFloat64Array, offset: int) -> Dictionary:
	var volume := metrics[offset + Metric.VOLUME]
	var buy := metrics[offset + Metric.BUY]
	var sell := metrics[offset + Metric.SELL]
	return {
		"buy": buy, "sell": sell, "unknown": metrics[offset + Metric.UNKNOWN], "volume": volume,
		"notional": metrics[offset + Metric.NOTIONAL], "retained": metrics[offset + Metric.RETAINED],
		"inferred": metrics[offset + Metric.INFERRED], "count": int(metrics[offset + Metric.COUNT]),
		"first_ts": int(metrics[offset + Metric.FIRST_TS]), "last_ts": int(metrics[offset + Metric.LAST_TS]),
		"live_count": int(metrics[offset + Metric.LIVE_COUNT]),
	}


static func _roll_up(target: PackedFloat64Array, to: int, source: PackedFloat64Array, from: int) -> void:
	var first: float = source[from + Metric.FIRST_TS]
	if target[to + Metric.COUNT] == 0:
		target[to + Metric.FIRST_TS] = first
	else:
		target[to + Metric.FIRST_TS] = minf(target[to + Metric.FIRST_TS], first)
	target[to + Metric.LAST_TS] = maxf(target[to + Metric.LAST_TS], source[from + Metric.LAST_TS])
	for metric in range(Metric.FIRST_TS):
		target[to + metric] += source[from + metric]


func _advance_quote_index(previous: int, trade: Dictionary) -> int:
	var next := previous + 1
	while next < _quotes.size() and _event_time_precedes(_quotes[next], trade):
		next += 1
	return next - 1


func _effective_side(index: int, quote_index: int) -> int:
	var trade := _trades[index]
	if int(trade.side) != 0:
		return trade.side
	if trade.get("infer_side", true) == false:
		return 0
	var timestamp := int(trade.ts)
	var price := float(trade.price)
	if quote_index >= 0:
		var quote := _quotes[quote_index]
		if _usable_quote(quote, timestamp):
			var midpoint := (float(quote.bid) + float(quote.ask)) * 0.5
			var tolerance := maxf(0.0000001, absf(midpoint) * 0.000000001)
			if absf(price - midpoint) > tolerance:
				return 1 if price > midpoint else -1
	if index > 0:
		var previous := _trades[index - 1]
		if _event_time_precedes(previous, trade) and timestamp - int(previous.ts) <= TICK_MAX_AGE_MS:
			var difference := price - float(previous.price)
			if not is_zero_approx(difference):
				return 1 if difference > 0.0 else -1
	return 0


static func _usable_quote(quote: Dictionary, timestamp: int) -> bool:
	var age: int = timestamp - int(quote.ts)
	return quote.get("inference_eligible", true) and age >= 0 and age <= QUOTE_MAX_AGE_MS \
		and float(quote.bid) > 0.0 and float(quote.ask) > float(quote.bid)


func _flush_trades() -> void:
	if _pending_trades.is_empty():
		return
	if _pending_trades.size() < 5:
		for trade in _pending_trades:
			_trades.insert(_lower_bound(_trades, trade.ts, trade.sub_ms, trade._ordinal, trade._sequence), trade)
		_pending_trades.clear()
		return

	_pending_trades.sort_custom(_event_precedes)
	if _event_precedes(_pending_trades.back(), _trades.front()):
		_pending_trades.append_array(_trades)
		_trades = _pending_trades
		_pending_trades = []
		return

	var merged: Array[Dictionary] = []
	var main_index := 0
	var pending_index := 0
	while main_index < _trades.size() and pending_index < _pending_trades.size():
		if _event_precedes(_pending_trades[pending_index], _trades[main_index]):
			merged.append(_pending_trades[pending_index])
			pending_index += 1
		else:
			merged.append(_trades[main_index])
			main_index += 1
	for index in range(main_index, _trades.size()):
		merged.append(_trades[index])
	for index in range(pending_index, _pending_trades.size()):
		merged.append(_pending_trades[index])
	_trades = merged
	_pending_trades.clear()


static func _event_time_precedes(left: Dictionary, right: Dictionary) -> bool:
	if int(left.ts) == int(right.ts):
		return int(left.sub_ms) < int(right.sub_ms)
	return int(left.ts) < int(right.ts)


static func _event_precedes(left: Dictionary, right: Dictionary) -> bool:
	if int(left.ts) == int(right.ts) and int(left.sub_ms) == int(right.sub_ms):
		var a: String = left.get("_sequence", "")
		var b: String = right.get("_sequence", "")
		if a != b:
			return _sequence_precedes(a, b)
		return int(left._ordinal) < int(right._ordinal)
	return _event_time_precedes(left, right)


static func _lower_bound(records: Array[Dictionary], timestamp: int, fraction: int = 0, ordinal: int = 0,
		sequence: String = "") -> int:
	var left := 0
	var right := records.size()
	while left < right:
		@warning_ignore("integer_division")
		var middle := (left + right) / 2
		var record := records[middle]
		if int(record.ts) < timestamp:
			left = middle + 1
		elif int(record.ts) == timestamp and int(record.sub_ms) < fraction:
			left = middle + 1
		elif int(record.ts) == timestamp and int(record.sub_ms) == fraction:
			var record_sequence: String = record.get("_sequence", "")
			if _sequence_precedes(record_sequence, sequence) or (record_sequence == sequence and int(record._ordinal) < ordinal):
				left = middle + 1
			else:
				right = middle
		else:
			right = middle
	return left


static func _execution_sequence(record: Dictionary) -> String:
	var sequence: String = str(record.get("trade_id", ""))
	return sequence if sequence.is_valid_int() and sequence.begins_with("+") == false \
		and sequence.begins_with("-") == false else ""


static func _sequence_precedes(left: String, right: String) -> bool:
	if left.length() != right.length():
		return left.length() < right.length()
	return left < right


static func _fractional_time(record: Dictionary) -> int:
	var fraction: Variant = record.get("sub_ms", 0)
	return clampi(int(fraction), 0, 999_999) if _finite_number(fraction) else 0


static func _finite_number(value: Variant) -> bool:
	return (value is int or value is float) and is_finite(float(value))
