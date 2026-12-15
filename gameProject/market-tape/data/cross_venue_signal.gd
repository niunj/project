extends RefCounted

# Use one instance for a caller-verified pair of equivalent instruments. A ready
# result is a paper candidate. The alert admission layer owns validation.
const PROFILE := "cross_venue_lead_5s_v1"
const HORIZON_SECONDS := 5
const WINDOW_MS := 1_000
const MAX_WIRE_DELAY_MS := 500
const MAX_CLOCK_SKEW_MS := 100
const MAX_SAMPLE_AGE_MS := 750
const MIN_REFERENCE_PRINTS := 3
const MIN_REFERENCE_MOVE_BP := 4.0
const MAX_CAUGHT_UP_SHARE := 0.45
const MAX_OPPOSITE_MOVE_BP := 1.0
const MIN_LOCAL_PRINTS := 2
const MIN_LOCAL_NOTIONAL := 100.0
const MIN_LOCAL_FLOW_SHARE := 0.30
const MIN_BOOK_IMBALANCE := 0.20
const MAX_SPREAD_BP := 8.0
const STATUS_MESSAGES := {
	"waiting_reference": "等待参考市场的实时成交",
	"reference_delayed": "参考市场成交延迟过高",
	"reference_move_too_small": "参考市场位移不足",
	"reference_not_confirmed": "参考市场位移尚未确认",
	"okx_quote_delayed": "OKX 盘口延迟过高或报价无效",
	"waiting_okx_book": "等待 OKX 的前后盘口",
	"okx_already_moved": "OKX 已跟随参考市场位移",
	"okx_moving_opposite": "OKX 正向相反方向移动",
	"okx_trade_delayed": "OKX 成交延迟过高",
	"waiting_okx_trades": "等待 OKX 的跟随成交",
	"okx_flow_unconfirmed": "OKX 主动成交方向与参考市场不一致",
	"okx_book_unconfirmed": "OKX 盘口尚未确认或价差过宽",
	"candidate": "跨市场条件已满足，待验证",
}


class Tape:
	const KEEP_MS := 4_000
	const MAX_ROWS := 4_096
	var rows: Array[Dictionary] = []
	var ids := {}
	var first := 0
	var delayed_receipts: Array[int] = []

	func append(row: Dictionary) -> bool:
		var last: Dictionary = rows.back() if first < rows.size() else {}
		if not last.is_empty() and (row.received_ms < last.received_ms or row.ts < last.ts):
			return false
		var id: String = row.get("id", "")
		if not id.is_empty():
			if ids.has(id):
				return false
			ids[id] = true
		elif not last.is_empty() and row.ts == last.ts and row.get("bid") == last.get("bid") \
				and row.get("ask") == last.get("ask") and row.get("bid_size") == last.get("bid_size") \
				and row.get("ask_size") == last.get("ask_size"):
			return false
		rows.append(row)
		while row.received_ms - int(rows[first].received_ms) > KEEP_MS or rows.size() - first > MAX_ROWS:
			ids.erase(str(rows[first].get("id", "")))
			first += 1
		if first >= 1_024 and first * 2 >= rows.size():
			rows = rows.slice(first)
			first = 0
		return true

	func latest(cutoff_ms: int) -> Dictionary:
		for index in range(rows.size() - 1, first - 1, -1):
			if rows[index].received_ms <= cutoff_ms:
				return rows[index]
		return {}

	func between(start_ms: int, end_ms: int) -> Array[Dictionary]:
		var found: Array[Dictionary] = []
		for index in range(rows.size() - 1, first - 1, -1):
			var row: Dictionary = rows[index]
			if row.received_ms < start_ms:
				break
			if row.received_ms <= end_ms:
				found.append(row)
		found.reverse()
		return found

	func delayed_at(now_ms: int, latest_row: Dictionary) -> bool:
		for index in range(delayed_receipts.size() - 1, -1, -1):
			if delayed_receipts[index] <= now_ms:
				return delayed_receipts[index] >= int(latest_row.get("received_ms", -1))
		return false

	func mark_delayed(received_ms: int) -> void:
		if not delayed_receipts.is_empty() and delayed_receipts.back() >= received_ms:
			return
		delayed_receipts.append(received_ms)
		while received_ms - delayed_receipts.front() > KEEP_MS or delayed_receipts.size() > MAX_ROWS:
			delayed_receipts.pop_front()


var _reference := Tape.new()
var _okx_trades := Tape.new()
var _okx_quotes := Tape.new()


func reset() -> void:
	_reference = Tape.new()
	_okx_trades = Tape.new()
	_okx_quotes = Tape.new()


func observe_reference(trade: Dictionary, received_ms: int) -> bool:
	return _observe_trade(_reference, trade, received_ms, false)


func observe_okx_trade(trade: Dictionary, received_ms: int) -> bool:
	return _observe_trade(_okx_trades, trade, received_ms, true)


func observe_okx_quote(quote: Dictionary, received_ms: int) -> bool:
	if not _valid_timing(_okx_quotes, quote, received_ms):
		return false
	var bid := _positive(quote.get("bid"))
	var ask := _positive(quote.get("ask"))
	var bid_size := _positive(quote.get("bid_size"))
	var ask_size := _positive(quote.get("ask_size"))
	if bid == 0.0 or ask <= bid or bid_size == 0.0 or ask_size == 0.0 \
			or not is_finite(bid + ask) or not is_finite(bid_size + ask_size):
		_okx_quotes.mark_delayed(received_ms)
		return false
	return _okx_quotes.append({"ts": quote.ts, "received_ms": received_ms, "bid": bid, "ask": ask,
		"bid_size": bid_size, "ask_size": ask_size})


func evaluate(now_ms: int) -> Dictionary:
	var result := _evaluate(now_ms)
	result.status_text = STATUS_MESSAGES[result.status]
	return result


func _evaluate(now_ms: int) -> Dictionary:
	var result := {"ready": false, "status": "waiting_reference", "direction": "", "ts": now_ms}
	var last_reference := _reference.latest(now_ms)
	if _reference.delayed_at(now_ms, last_reference):
		result.status = "reference_delayed"
		return result
	if not _fresh(last_reference, now_ms):
		return result
	var split := now_ms - WINDOW_MS
	var earlier := _reference.between(split - WINDOW_MS, split - 1)
	var later := _reference.between(split, now_ms)
	if not _ample_reference(earlier) or not _ample_reference(later):
		return result
	var reference_before := _median_price(earlier)
	var reference_after := _median_price(later)
	var reference_move := _move_bp(reference_before, reference_after)
	result.reference_move_bp = reference_move
	result.reference_price_before = reference_before
	result.reference_price_after = reference_after
	result.reference_earlier_count = earlier.size()
	result.reference_recent_count = later.size()
	result.status = "reference_move_too_small"
	if absf(reference_move) < MIN_REFERENCE_MOVE_BP:
		return result
	var direction_sign := 1 if reference_move > 0.0 else -1
	result.direction = "up" if direction_sign == 1 else "down"
	var confirmation := _reference_confirmation(later, reference_before, direction_sign)
	if confirmation.is_empty() \
			or direction_sign * _move_bp(reference_before, last_reference.price) < MIN_REFERENCE_MOVE_BP * 0.5:
		result.status = "reference_not_confirmed"
		return result
	var confirmed_ms: int = confirmation.received_ms
	var earliest_local_exchange_ms: int = confirmation.ts - MAX_CLOCK_SKEW_MS
	result.reference_confirmed_ms = confirmed_ms
	result.reference_confirmed_exchange_ms = confirmation.ts
	var last_quote := _okx_quotes.latest(now_ms)
	var old_quote := _okx_quotes.latest(split)
	if _okx_quotes.delayed_at(now_ms, last_quote):
		result.status = "okx_quote_delayed"
		return result
	if not _fresh(last_quote, now_ms) or not _fresh(old_quote, split):
		result.status = "waiting_okx_book"
		return result
	var previous_mid := (float(old_quote.bid) + float(old_quote.ask)) * 0.5
	var current_mid := (float(last_quote.bid) + float(last_quote.ask)) * 0.5
	var local_move := _move_bp(previous_mid, current_mid)
	var aligned_move: float = direction_sign * local_move
	var imbalance: float = (last_quote.bid_size - last_quote.ask_size) / (last_quote.bid_size + last_quote.ask_size)
	var spread_bp := (float(last_quote.ask) - float(last_quote.bid)) / current_mid * 10_000.0
	result.okx_move_bp = local_move
	result.okx_mid_before = previous_mid
	result.okx_mid_after = current_mid
	result.book_imbalance = imbalance
	result.spread_bp = spread_bp
	if aligned_move > MAX_CAUGHT_UP_SHARE * absf(reference_move):
		result.status = "okx_already_moved"
		return result
	if aligned_move < -MAX_OPPOSITE_MOVE_BP:
		result.status = "okx_moving_opposite"
		return result
	var latest_local := _okx_trades.latest(now_ms)
	if _okx_trades.delayed_at(now_ms, latest_local):
		result.status = "okx_trade_delayed"
		return result
	var local := _okx_trades.between(maxi(split, confirmed_ms + 1), now_ms)
	var notional := 0.0
	var signed_notional := 0.0
	var last_exchange := -1
	var distinct_prints := 0
	var print_count := 0
	var latest_support := {}
	for trade: Dictionary in local:
		if int(trade.ts) < earliest_local_exchange_ms:
			continue
		latest_support = trade
		print_count += 1
		notional += float(trade.notional)
		signed_notional += float(trade.notional) * float(trade.side)
		if trade.ts != last_exchange:
			distinct_prints += 1
			last_exchange = trade.ts
	var flow := signed_notional / notional if notional > 0.0 else 0.0
	result.local_notional = notional
	result.local_signed_notional = signed_notional
	result.local_signed_flow = flow
	result.local_print_count = print_count
	result.local_distinct_print_count = distinct_prints
	if not _fresh(latest_support, now_ms) or distinct_prints < MIN_LOCAL_PRINTS \
			or not is_finite(notional) or notional < MIN_LOCAL_NOTIONAL:
		result.status = "waiting_okx_trades"
		return result
	if direction_sign * flow < MIN_LOCAL_FLOW_SHARE:
		result.status = "okx_flow_unconfirmed"
		return result
	if last_quote.received_ms <= confirmed_ms or int(last_quote.ts) < earliest_local_exchange_ms \
			or direction_sign * imbalance < MIN_BOOK_IMBALANCE or spread_bp > MAX_SPREAD_BP:
		result.status = "okx_book_unconfirmed"
		return result
	result.ready = true
	result.status = "candidate"
	result.candidate = {"source": "live", "ts": now_ms, "direction": result.direction,
		"horizon_seconds": HORIZON_SECONDS, "profile_id": PROFILE,
		"bid": last_quote.bid, "ask": last_quote.ask, "bid_size": last_quote.bid_size, "ask_size": last_quote.ask_size,
		"quote_ts": last_quote.ts, "quote_received_ms": last_quote.received_ms}
	return result


func _observe_trade(tape: Tape, trade: Dictionary, received_ms: int, need_side: bool) -> bool:
	if not _valid_timing(tape, trade, received_ms):
		return false
	var raw_id: Variant = trade.get("id")
	if raw_id == null or (raw_id is String and raw_id.is_empty()):
		raw_id = trade.get("trade_id")
	var id := str(raw_id) if raw_id is String or raw_id is int else ""
	var price := _positive(trade.get("price"))
	var size := _positive(trade.get("size"))
	var side := _trade_side(trade.get("side"))
	if id.is_empty() or price == 0.0 or (need_side and (side == 0 or size == 0.0)) or not is_finite(price * size):
		return false
	return tape.append({"ts": trade.ts, "received_ms": received_ms, "id": id,
		"price": price, "notional": price * size, "side": side})


static func _valid_timing(tape: Tape, row: Dictionary, received_ms: int) -> bool:
	var stamp: Variant = row.get("ts", 0)
	var eligible: Variant = row.get("inference_eligible", true)
	if str(row.get("source", "")) != "live" or not eligible is bool or not eligible \
			or str(row.get("time_basis", "exchange")) != "exchange" or not stamp is int or stamp <= 0 or received_ms <= 0:
		return false
	var delay: int = received_ms - stamp
	if delay < -MAX_CLOCK_SKEW_MS or delay > MAX_WIRE_DELAY_MS:
		tape.mark_delayed(received_ms)
		return false
	return true


static func _fresh(row: Dictionary, now_ms: int) -> bool:
	if row.is_empty():
		return false
	var arrival_age: int = now_ms - int(row.received_ms)
	var exchange_age: int = now_ms - int(row.ts)
	return arrival_age >= 0 and arrival_age <= MAX_SAMPLE_AGE_MS \
		and exchange_age >= -MAX_CLOCK_SKEW_MS and exchange_age <= MAX_SAMPLE_AGE_MS


static func _ample_reference(trades: Array[Dictionary]) -> bool:
	return trades.size() >= MIN_REFERENCE_PRINTS and trades.front().ts < trades.back().ts


static func _median_price(trades: Array[Dictionary]) -> float:
	var prices: Array[float] = []
	for trade: Dictionary in trades:
		prices.append(trade.price)
	prices.sort()
	@warning_ignore("integer_division")
	var middle := prices.size() / 2
	return prices[middle] if prices.size() % 2 else prices[middle - 1] * 0.5 + prices[middle] * 0.5


static func _reference_confirmation(trades: Array[Dictionary], before: float, direction_sign: int) -> Dictionary:
	var prior_stamp := -1
	for trade: Dictionary in trades:
		if direction_sign * _move_bp(before, trade.price) < MIN_REFERENCE_MOVE_BP:
			prior_stamp = -1
		elif prior_stamp < 0:
			prior_stamp = trade.ts
		elif prior_stamp < trade.ts:
			return trade
	return {}


static func _trade_side(side: Variant) -> int:
	if side is int or side is float:
		return 1 if side == 1 else -1 if side == -1 else 0
	if side is String:
		return 1 if side == "buy" else -1 if side == "sell" else 0
	return 0


static func _move_bp(before: float, after: float) -> float:
	return (log(after) - log(before)) * 10_000.0


static func _positive(value: Variant) -> float:
	if (value is float or value is int) and is_finite(float(value)) and float(value) > 0.0:
		return float(value)
	return 0.0
