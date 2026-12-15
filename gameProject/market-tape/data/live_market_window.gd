extends RefCounted

const RETENTION_MS := 915_000

var trade_stream_since := 0
var _books: Array[Dictionary] = []
var _flow: Dictionary = {}
var _seen_trades: Dictionary = {}
var _last_book_ts := 0
var _last_prune := 0


func clear() -> void:
	_books.clear()
	_flow.clear()
	_seen_trades.clear()
	_last_book_ts = 0
	_last_prune = 0
	trade_stream_since = 0


func set_trade_stream(now_ms: int, online: bool) -> void:
	if not online:
		trade_stream_since = 0
		_flow.clear()
	elif trade_stream_since == 0:
		trade_stream_since = now_ms


## Returns false if the local receive clock moved backwards.
func note_quote(quote: Dictionary, max_age_ms: int) -> bool:
	if quote.get("source") != "live":
		return true
	var exchange_time := int(quote.get("ts", 0))
	var arrival := _received(quote)
	if exchange_time <= 0 or exchange_time < _last_book_ts:
		return true
	if not _books.is_empty() and arrival < int(_books.back().received_ts):
		return false
	_last_book_ts = exchange_time
	var book := {"ts": exchange_time, "received_ts": arrival, "bid": float(quote.get("bid", 0.0)),
		"ask": float(quote.get("ask", 0.0)), "bid_size": float(quote.get("bid_size", 0.0)),
		"ask_size": float(quote.get("ask_size", 0.0))}
	# Decisions and fills are on whole seconds. Keep the final quote available at each boundary.
	if not _books.is_empty() and _ceil_second(arrival) == _ceil_second(int(_books.back().received_ts)):
		_books[-1] = book
	else:
		_books.append(book)
	_prune(arrival, max_age_ms)
	return true


func note_trade(trade: Dictionary, max_age_ms: int) -> void:
	if trade.get("source") != "live":
		return
	var arrival := _received(trade)
	var exchange_time := int(trade.get("ts", 0))
	var side := int(trade.get("side", 0))
	var notional := float(trade.get("price", 0.0)) * float(trade.get("size", 0.0))
	if absi(side) != 1 or not is_finite(notional) or notional <= 0.0 \
			or exchange_time <= 0 or absi(arrival - exchange_time) > max_age_ms:
		return
	var id := str(trade.get("trade_id", ""))
	if not id.is_empty():
		if _seen_trades.has(id):
			return
		_seen_trades[id] = arrival
	_prune(arrival, max_age_ms)
	var bin := _ceil_second(arrival)
	var totals: PackedFloat64Array = _flow.get(bin, PackedFloat64Array([0.0, 0.0]))
	totals[0] += notional * side
	totals[1] += notional
	_flow[bin] = totals


func book_at(at_ms: int, max_age_ms: int) -> Dictionary:
	var low := 0
	var high := _books.size()
	while low < high:
		var center := (low + high) >> 1
		if int(_books[center].received_ts) <= at_ms:
			low = center + 1
		else:
			high = center
	if low == 0:
		return {}
	var book := _books[low - 1]
	if at_ms - int(book.received_ts) > max_age_ms or absi(at_ms - int(book.ts)) > max_age_ms \
			or not (0.0 < book.bid and book.bid < book.ask and book.bid_size > 0.0 and book.ask_size > 0.0) \
			or not (is_finite(book.ask) and is_finite(book.bid_size + book.ask_size)):
		return {}
	return book


func features(origin: int, book: Dictionary, max_age_ms: int, return_seconds: Array[int],
		flow_seconds: Array[int]) -> Dictionary:
	if book.is_empty():
		return {}
	var mid := _mid(book)
	var depth: float = book.bid_size + book.ask_size
	var result := {"bbo_imbalance": (float(book.bid_size) - float(book.ask_size)) / depth,
		"spread_bp": 10_000.0 * (float(book.ask) - float(book.bid)) / mid, "depth_log": log(1.0 + depth)}
	for seconds: int in return_seconds:
		var earlier := book_at(origin - seconds * 1_000, max_age_ms)
		if earlier.is_empty():
			return {}
		result["ret_%ds_bp" % seconds] = 10_000.0 * log(mid / _mid(earlier))
	for seconds: int in flow_seconds:
		result["flow_%ds" % seconds] = _flow_at(origin, seconds)
	return result


func _flow_at(origin: int, seconds: int) -> float:
	var signed_notional := 0.0
	var gross_notional := 0.0
	for stamp in range(origin - (seconds - 1) * 1_000, origin + 1_000, 1_000):
		if _flow.has(stamp):
			var totals: PackedFloat64Array = _flow[stamp]
			signed_notional += totals[0]
			gross_notional += totals[1]
	return signed_notional / gross_notional if gross_notional > 0.0 else 0.0


func _prune(now_ms: int, max_age_ms: int) -> void:
	if now_ms < _last_prune + 5_000:
		return
	var start := now_ms - RETENTION_MS
	var index := 0
	while index < _books.size() and int(_books[index].received_ts) < start:
		index += 1
	if index > 0:
		_books = _books.slice(index)
	for stamp: int in _flow.keys():
		if stamp < start:
			_flow.erase(stamp)
	for id: String in _seen_trades.keys():
		if int(_seen_trades[id]) < now_ms - 2 * max_age_ms:
			_seen_trades.erase(id)
	_last_prune = now_ms


static func _mid(book: Dictionary) -> float:
	return (float(book.bid) + float(book.ask)) * 0.5


static func _ceil_second(timestamp: int) -> int:
	return timestamp + posmod(-timestamp, 1_000)


static func _received(record: Dictionary) -> int:
	return int(record.get("received_ts", Time.get_unix_time_from_system() * 1_000.0))
