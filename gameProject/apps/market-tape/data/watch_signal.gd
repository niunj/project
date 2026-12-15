extends RefCounted

const PROFILE := "bbo_spread_5s_v1"
const HORIZON_MS := 5_000
const DAY_MS := 86_400_000
const MAX_QUOTE_AGE_MS := 1_750
const MAX_CANDIDATE_QUOTE_AGE_MS := 750
const MAX_CLOCK_DELAY_MS := 500
const MIN_IMBALANCE := 0.80
const MAX_SPREAD_BP := 8.0
const RECENT_DAYS := 14
const MIN_DAYS := 3
const MIN_DAY_COUNT := 20
const MIN_COUNT := 100
const MIN_HIT_RATE := 0.80
const MIN_LOWER_BOUND := 0.70
const DIRECTIONS := ["up", "down"]

var revision := 0
var profile_id: String
var _quote: Dictionary = {}
var _pending: Dictionary = {}
var _days: Dictionary = {}
var _last_clock := -1


func _init(id: String = PROFILE) -> void:
	profile_id = id


func restore(saved: Dictionary) -> void:
	_days.clear()
	for day: Variant in saved:
		if not str(day).is_valid_int() or not saved[day] is Dictionary:
			continue
		var counts: Dictionary = {}
		for direction: String in DIRECTIONS:
			var row: Variant = saved[day].get(direction)
			if row is Array and row.size() == 2 and row[0] is int and row[1] is int \
					and row[0] >= 0 and row[0] <= row[1] and row[1] <= DAY_MS / HORIZON_MS:
				counts[direction] = row.duplicate()
		if not counts.is_empty():
			_days[str(day)] = counts


func snapshot() -> Dictionary:
	return _days.duplicate(true)


func observe(quote: Dictionary, received_ms: int) -> void:
	var stamp := int(quote.get("ts", 0))
	var bid := float(quote.get("bid", 0.0))
	var ask := float(quote.get("ask", 0.0))
	var bid_size := float(quote.get("bid_size", 0.0))
	var ask_size := float(quote.get("ask_size", 0.0))
	if stamp <= 0 or stamp < int(_quote.get("ts", 0)) or stamp > received_ms + MAX_CLOCK_DELAY_MS:
		return
	if not is_finite(bid + ask + bid_size + ask_size) or bid <= 0.0 or ask <= bid \
			or bid_size <= 0.0 or ask_size <= 0.0:
		invalidate_quote()
		return
	_quote = {"ts": stamp, "seen": received_ms, "bid": bid, "ask": ask,
		"bid_size": bid_size, "ask_size": ask_size}


func invalidate_quote() -> void:
	_quote.clear()
	if not _pending.is_empty():
		_pending["invalidated"] = true


func tick(now_ms: int) -> Dictionary:
	@warning_ignore("integer_division")
	var clock := now_ms / HORIZON_MS * HORIZON_MS
	if clock <= _last_clock or now_ms - clock > MAX_CLOCK_DELAY_MS:
		return {}
	_last_clock = clock
	var fresh := _is_fresh(now_ms)
	if not _pending.is_empty():
		_settle(fresh and int(_pending.expiry) == clock)
	if not fresh:
		return {}

	var bid: float = _quote.bid
	var ask: float = _quote.ask
	var imbalance: float = (float(_quote.bid_size) - float(_quote.ask_size)) \
		/ (float(_quote.bid_size) + float(_quote.ask_size))
	if absf(imbalance) < MIN_IMBALANCE or (ask - bid) / ((ask + bid) * 0.5) * 10_000.0 > MAX_SPREAD_BP:
		return {}
	var direction := "up" if imbalance > 0.0 else "down"
	return _begin(direction, now_ms, clock + HORIZON_MS)


func tick_candidate(now_ms: int, direction: String = "") -> Dictionary:
	var fresh := _is_fresh(now_ms)
	var candidate_quote := fresh and now_ms - int(_quote.ts) <= MAX_CANDIDATE_QUOTE_AGE_MS \
		and now_ms - int(_quote.seen) <= MAX_CANDIDATE_QUOTE_AGE_MS
	if not _pending.is_empty():
		var expiry: int = _pending.expiry
		if now_ms < expiry:
			return {}
		_settle(candidate_quote and now_ms - expiry <= MAX_CLOCK_DELAY_MS)
	if direction in DIRECTIONS and candidate_quote:
		return _begin(direction, now_ms, now_ms + HORIZON_MS)
	return {}


func finish_missing_candidate() -> void:
	if not _pending.is_empty():
		_settle(false)


func _settle(timely: bool) -> void:
	var hit := false
	if timely and not _pending.get("invalidated", false) and int(_quote.seen) > int(_pending.seen):
		hit = float(_quote.bid) > float(_pending.ask) if _pending.direction == "up" \
			else float(_quote.ask) < float(_pending.bid)
	_record(_day(int(_pending.ts)), _pending.direction, hit)
	_pending.clear()


func _begin(direction: String, now_ms: int, expiry: int) -> Dictionary:
	var bid: float = _quote.bid
	var ask: float = _quote.ask
	_pending = {"ts": now_ms, "expiry": expiry, "seen": _quote.seen,
		"direction": direction, "bid": bid, "ask": ask}
	var stats := evidence(direction, now_ms)
	if not stats.verified:
		return {}
	return {
		"candidate": {"source": "live", "ts": now_ms, "direction": direction, "horizon_seconds": 5,
			"profile_id": profile_id, "bid": bid, "ask": ask},
		"profile": {"id": profile_id, "horizon_seconds": 5, "direction": direction, "n": stats.n,
			"days": stats.days, "hit_rate": stats.hit_rate, "lower_bound": stats.lower_bound},
	}


func evidence(direction: String, now_ms: int) -> Dictionary:
	var day := _day(now_ms)
	var hits := 0
	var count := 0
	var target_days := 0
	var current: Dictionary = _days.get(str(day), {})
	var observed := int(current.get(direction, [0, 0])[1])
	for offset in range(1, RECENT_DAYS + 1):
		var rows: Dictionary = _days.get(str(day - offset), {})
		var row: Array = rows.get(direction, [0, 0])
		observed += int(row[1])
		if int(row[1]) < MIN_DAY_COUNT:
			continue
		hits += int(row[0])
		count += int(row[1])
		if float(row[0]) / float(row[1]) >= MIN_HIT_RATE:
			target_days += 1
	var hit_rate := float(hits) / maxi(1, count)
	var lower := _wilson_lower(hit_rate, count)
	return {"n": count, "observed": observed, "days": target_days, "hit_rate": hit_rate, "lower_bound": lower,
		"verified": target_days >= MIN_DAYS and count >= MIN_COUNT \
			and hit_rate >= MIN_HIT_RATE and lower > MIN_LOWER_BOUND}


func _is_fresh(now_ms: int) -> bool:
	if _quote.is_empty():
		return false
	var receive_age: int = now_ms - int(_quote.seen)
	var feed_age: int = now_ms - int(_quote.ts)
	return receive_age >= 0 and receive_age <= MAX_QUOTE_AGE_MS \
		and feed_age >= -MAX_CLOCK_DELAY_MS and feed_age <= MAX_QUOTE_AGE_MS


func _record(day: int, direction: String, hit: bool) -> void:
	var key := str(day)
	var previous: Dictionary = _days.get(key, {})
	var row: Array = previous.get(direction, [0, 0])
	row[0] += int(hit)
	row[1] += 1
	previous[direction] = row
	_days[key] = previous
	for old: String in _days.keys():
		if day - int(old) > RECENT_DAYS:
			_days.erase(old)
	revision += 1


static func _day(stamp: int) -> int:
	@warning_ignore("integer_division")
	return stamp / DAY_MS


static func _wilson_lower(hit_rate: float, count: int) -> float:
	if count == 0:
		return 0.0
	var z := 1.96
	var n := float(count)
	var adjustment := z * z / n
	return (hit_rate + adjustment * 0.5 - z * sqrt(hit_rate * (1.0 - hit_rate) / n \
		+ adjustment / (4.0 * n))) / (1.0 + adjustment)
