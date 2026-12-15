extends RefCounted

const MAX_ENDPOINT_AGE_MS := 10_000
const MAX_EXECUTION_GAP_MS := 45_000
const MAX_LOOKBACK_MS := 7 * 24 * 60 * 60 * 1_000
const MAX_WINDOWS := 192
const MAX_TRADE_TRANSITIONS := 300_000
const MIN_SAMPLES := 30
const SMOOTHING := 0.5

var _cache: Dictionary = {}


# The tape must be ordered by execution time. A caller can provide a nonnegative
# history epoch to reuse estimates across appends. Change it after a market
# switch or any edit to already-loaded executions. Omit it for an uncached read.
func estimate(trades: Array[Dictionary], as_of_ms: int, horizon_seconds: int,
		history_epoch: int = -1) -> Dictionary:
	if trades.is_empty() or as_of_ms <= 0 or horizon_seconds <= 0 or horizon_seconds > 1_800:
		return {}
	var span_ms := horizon_seconds * 1_000
	@warning_ignore("integer_division")
	var end_ms := ((as_of_ms - 1) / span_ms) * span_ms
	var end_index := _upper_bound(trades, end_ms, 0, trades.size()) - 1
	if end_index < 1:
		return {}
	var key := [history_epoch, end_ms, end_index]
	var cached: Dictionary = _cache.get(horizon_seconds, {})
	if history_epoch >= 0 and cached.get("key") == key:
		return cached.result
	var result := _collect(trades, end_ms, end_index, span_ms)
	if history_epoch >= 0:
		_cache[horizon_seconds] = {"key": key, "result": result}
	return result


func _collect(trades: Array[Dictionary], expiry_ms: int, expiry_index: int,
		span_ms: int) -> Dictionary:
	var first_index := maxi(0, expiry_index - MAX_TRADE_TRANSITIONS)
	var earlier_limit := expiry_ms - MAX_LOOKBACK_MS
	var up_count := 0
	var down_count := 0
	var flat_count := 0
	var first_matched_ts := 0
	var last_matched_ts := 0
	for window in range(MAX_WINDOWS):
		var origin_ms := expiry_ms - span_ms
		if origin_ms < earlier_limit:
			break
		var origin_index := _upper_bound(trades, origin_ms, first_index, expiry_index + 1) - 1
		if origin_index < first_index:
			break
		var origin_ts: int = trades[origin_index].ts
		var expiry_ts: int = trades[expiry_index].ts
		var fresh := (origin_index < expiry_index and origin_ms - origin_ts <= MAX_ENDPOINT_AGE_MS
			and expiry_ms - expiry_ts <= MAX_ENDPOINT_AGE_MS)
		if fresh and _continuous(trades, origin_index, expiry_index):
			var origin_price: float = trades[origin_index].price
			var expiry_price: float = trades[expiry_index].price
			if expiry_price > origin_price:
				up_count += 1
			elif expiry_price < origin_price:
				down_count += 1
			else:
				flat_count += 1
			first_matched_ts = origin_ts
			if last_matched_ts == 0:
				last_matched_ts = expiry_ts
		expiry_ms = origin_ms
		expiry_index = origin_index
	var result := from_counts(up_count, down_count, flat_count)
	if result.is_empty():
		return {}
	result["lookback_first_ts"] = first_matched_ts
	result["lookback_last_ts"] = last_matched_ts
	return result


static func from_counts(up_count: int, down_count: int, flat_count: int) -> Dictionary:
	var count := up_count + down_count + flat_count
	if count < MIN_SAMPLES or mini(up_count, mini(down_count, flat_count)) < 0:
		return {}
	var total := count + 3.0 * SMOOTHING
	return {
		"source": "historical_frequency",
		"up": (up_count + SMOOTHING) / total,
		"down": (down_count + SMOOTHING) / total,
		"flat": (flat_count + SMOOTHING) / total,
		"up_count": up_count, "down_count": down_count, "flat_count": flat_count, "count": count,
	}


static func _continuous(trades: Array[Dictionary], first: int, last: int) -> bool:
	var previous_ts: int = trades[first].ts
	for index in range(first + 1, last + 1):
		var timestamp: int = trades[index].ts
		if timestamp - previous_ts > MAX_EXECUTION_GAP_MS:
			return false
		previous_ts = timestamp
	return true


static func _upper_bound(trades: Array[Dictionary], timestamp: int, left: int, right: int) -> int:
	while left < right:
		@warning_ignore("integer_division")
		var middle := (left + right) / 2
		if int(trades[middle].ts) <= timestamp:
			left = middle + 1
		else:
			right = middle
	return left
