extends RefCounted

const SAMPLE_MS := 5_000
const BUCKET_MS := 30_000
const MAX_GAP_MS := 75_000
const MIN_COVERAGE_MS := 120_000
const MIN_BUCKETS := 5
const MIN_NOISE_LOG := 0.00015


static func analyze(ordered_trades: Array[Dictionary], end_ts: int, lookback_seconds: int = 900) -> Dictionary:
	lookback_seconds = clampi(lookback_seconds, 60, 1_800)
	var result := {
		"direction": "insufficient", "label": "样本不足", "reason": "等待逐笔成交",
		"change_pct": 0.0, "observed_seconds": 0, "lookback_seconds": lookback_seconds,
		"sample_count": 0, "anchor_ts": 0, "start_ts": 0, "threshold_pct": 0.0,
		"start_price": 0.0, "end_price": 0.0, "start_price_ts": 0, "end_price_ts": 0,
	}
	if ordered_trades.is_empty() or end_ts < 0:
		return result
	if end_ts == 0:
		end_ts = int(ordered_trades.back().ts)
	var past_anchor := _after_time(ordered_trades, end_ts, ordered_trades.size())
	if past_anchor == 0:
		return result

	var anchor_ts := int(ordered_trades[past_anchor - 1].ts)
	result.anchor_ts = anchor_ts
	result.start_ts = anchor_ts
	if end_ts - anchor_ts > MAX_GAP_MS:
		result.reason = "观察终点附近无近期成交"
		return result
	var sampled := _sample_buckets(ordered_trades, past_anchor, anchor_ts, lookback_seconds * 1_000)
	var prices: Array[float] = sampled.prices
	var positions: Array[int] = sampled.positions
	var observed_ms: int = anchor_ts - int(sampled.start_ts)
	result.start_ts = sampled.start_ts
	result.sample_count = sampled.count
	result.observed_seconds = floori(observed_ms / 1_000.0)
	var required_ms := maxi(MIN_COVERAGE_MS, mini(300_000, roundi(lookback_seconds * 600.0)))
	if observed_ms < required_ms or prices.size() < MIN_BUCKETS:
		result.reason = "连续成交样本不足"
		return result

	# First and last medians give the displayed change. The typical slopes of
	# all separated pairs must agree before assigning a directional trend.
	var edge_count := clampi(floori(prices.size() * 0.2), 1, 3)
	var start_log := _median(prices.slice(0, edge_count))
	var end_log := _median(prices.slice(-edge_count))
	var log_change := end_log - start_log
	var price_times: Array[int] = sampled.price_times
	var edge_middle := floori(edge_count / 2.0)
	result.start_price = exp(start_log)
	result.end_price = exp(end_log)
	result.start_price_ts = price_times[edge_middle]
	result.end_price_ts = price_times[prices.size() - edge_count + edge_middle]
	var steps: Array[float] = []
	var slopes: Array[float] = []
	for i in range(1, prices.size()):
		var step := float(positions[i] - positions[i - 1])
		steps.append(absf(prices[i] - prices[i - 1]) / sqrt(step))
		for j in range(i - 1):
			var separation := float(positions[i] - positions[j])
			slopes.append((prices[i] - prices[j]) / separation)
	var span := float(positions.back() - positions.front())
	var threshold := maxf(MIN_NOISE_LOG, 1.5 * _median(steps) * sqrt(span))
	var slope_change := _median(slopes) * span
	result.change_pct = (exp(log_change) - 1.0) * 100.0
	result.threshold_pct = (exp(threshold) - 1.0) * 100.0
	result.direction = "range"
	result.label = "区间震荡"
	result.reason = "首尾价格变化和中位斜率未同时超出波动阈值"
	if log_change > threshold and slope_change > threshold:
		result.direction = "up"
		result.label = "近段上涨"
		result.reason = "首尾价格和中位斜率均指向上涨"
	elif log_change < -threshold and slope_change < -threshold:
		result.direction = "down"
		result.label = "近段下跌"
		result.reason = "首尾价格和中位斜率均指向下跌"
	return result


static func _sample_buckets(trades: Array[Dictionary], past_anchor: int, anchor_ts: int, span_ms: int) -> Dictionary:
	var samples: Array[Array] = []
	samples.resize(ceili(float(span_ms) / BUCKET_MS))
	for index in samples.size():
		samples[index] = []
	var end := past_anchor
	var most_recent_sample := anchor_ts
	var start_ts := anchor_ts
	var count := 0
	for offset in range(0, span_ms, SAMPLE_MS):
		if end == 0:
			break
		var right := anchor_ts - offset
		var left := anchor_ts - mini(offset + SAMPLE_MS, span_ms)
		var first := _after_time(trades, left - int(left == anchor_ts - span_ms), end)
		if first == end:
			if most_recent_sample - right >= MAX_GAP_MS:
				break
			continue
		var sample_ts := int(trades[end - 1].ts)
		if most_recent_sample - sample_ts > MAX_GAP_MS:
			break
		most_recent_sample = sample_ts
		start_ts = int(trades[first].ts)
		count += end - first
		@warning_ignore("integer_division")
		var bucket_index := offset / BUCKET_MS
		samples[bucket_index].append(log(float(trades[end - 1].price)))
		end = first

	var prices: Array[float] = []
	var positions: Array[int] = []
	var price_times: Array[int] = []
	for index in range(samples.size() - 1, -1, -1):
		if samples[index].size() >= 3:
			prices.append(_median(samples[index]))
			positions.append(samples.size() - 1 - index)
			price_times.append(maxi(start_ts, anchor_ts - index * BUCKET_MS - 15_000))
	return {"prices": prices, "positions": positions, "price_times": price_times, "start_ts": start_ts, "count": count}


static func _after_time(trades: Array[Dictionary], timestamp: int, right: int) -> int:
	var left := 0
	while left < right:
		@warning_ignore("integer_division")
		var middle := (left + right) / 2
		if int(trades[middle].ts) <= timestamp:
			left = middle + 1
		else:
			right = middle
	return left


static func _median(values: Array) -> float:
	var ordered := values.duplicate()
	ordered.sort()
	@warning_ignore("integer_division")
	var middle := ordered.size() / 2
	if ordered.size() % 2 == 0:
		return (float(ordered[middle - 1]) + float(ordered[middle])) * 0.5
	return float(ordered[middle])
