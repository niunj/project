extends SceneTree

const CrossVenueSignal := preload("res://data/cross_venue_signal.gd")
const WatchAlerts := preload("res://data/watch_alerts.gd")
const NOW := 1_797_000_002_000

var _failures: Array[String] = []


func _initialize() -> void:
	_check_supported_moves()
	_check_order_and_lag()
	_check_vetoes()
	for failure: String in _failures:
		printerr(failure)
	if _failures.is_empty():
		print("Cross-venue signal passed: medians, post-lead flow, book checks, and receipt-time causality")
	quit(0 if _failures.is_empty() else 1)


func _check_supported_moves() -> void:
	for side: int in [1, -1]:
		var model := _seed(side)
		var event := model.evaluate(NOW)
		var expected := "up" if side == 1 else "down"
		_expect(event.ready and event.status == "candidate" and event.direction == expected,
			"Mirrored reference and OKX confirmation permit a paper candidate")
		if not event.ready:
			continue
		_expect(event.reference_confirmed_ms == NOW - 620 and event.local_print_count == 2
			and event.local_notional >= 100.0 and side * event.local_signed_flow > 0.99,
			"Local volume comes from distinct prints strictly after the reference confirmation")
		_expect(absf(event.reference_move_bp) < 8.0 and absf(event.okx_move_bp) < 2.0,
			"Reference median rejects a single outlier and local movement is normalized in basis points")
		_expect(event.candidate.profile_id == CrossVenueSignal.PROFILE and event.candidate.quote_ts == NOW - 350
			and event.candidate.quote_received_ms == NOW - 340 and event.candidate.bid < event.candidate.ask,
			"Candidate carries the exact local quote, timestamps and profile")
		var alerts := WatchAlerts.new([], false)
		_expect(not alerts.try_publish({"provider": "okx", "symbol": "ANTHROPIC-USDT-SWAP"}, event.candidate, NOW),
			"A paper candidate alone cannot meet verified notification admission")


func _check_order_and_lag() -> void:
	var model := _seed(1)
	var earlier := model.evaluate(NOW)
	var duplicate := _trade("local-second", NOW - 100, 100.01, 1, 1.0)
	var replayed := _trade("history", NOW - 50, 100.01, 1, 2.0)
	replayed.source = "history"
	_expect(not model.observe_okx_trade(duplicate, NOW - 100) and not model.observe_okx_trade(replayed, NOW - 50),
		"Duplicate and backfilled executions cannot add support")
	var delayed := _trade("late-local", NOW - 1_000, 100.01, 1, 2.0)
	_expect(not model.observe_okx_trade(delayed, NOW - 20) and model.evaluate(NOW).status == "okx_trade_delayed",
		"A delayed local packet vetoes otherwise qualifying fresh evidence")
	var delayed_future := _trade("late-future", NOW - 700, 100.01, 1, 2.0)
	_expect(not model.observe_okx_trade(delayed_future, NOW + 100) and model.evaluate(NOW).status == "okx_trade_delayed",
		"Later delay markers cannot rewrite the earlier veto")
	var clean := _seed(1)
	var future := _trade("new-future", NOW + 100, 101.0, -1, 500.0)
	_expect(clean.observe_okx_trade(future, NOW + 100)
		and clean.observe_okx_quote(_quote(NOW + 101, 101.0, 10.0, 90.0), NOW + 101)
		and clean.evaluate(NOW) == earlier,
		"Future-arrival trade and quote events cannot change an earlier evaluation")
	_expect(not clean.evaluate(NOW + 2_000).ready, "Expired reference and book data cannot qualify")
	clean.reset()
	_expect(clean.evaluate(NOW).status == "waiting_reference", "Reset clears both venue histories")


func _check_vetoes() -> void:
	_expect(_seed(1, 0.12).evaluate(NOW).status == "okx_already_moved",
		"A market that already repriced is excluded")
	_expect(_seed(1, -0.03).evaluate(NOW).status == "okx_moving_opposite",
		"A material opposite local move is excluded")
	_expect(_seed(1, 0.01, -1).evaluate(NOW).status == "okx_flow_unconfirmed",
		"Opposite local taker pressure is excluded")
	_expect(_seed(1, 0.01, 1, -1).evaluate(NOW).status == "okx_book_unconfirmed",
		"Opposite local book pressure is excluded")
	_expect(_seed(1, 0.01, 1, 1, NOW - 670).evaluate(NOW).status == "okx_book_unconfirmed",
		"A local book seen before reference confirmation cannot confirm the signal")
	_expect(_seed(1, 0.01, 1, 1, NOW - 340, 450).evaluate(NOW).status == "waiting_okx_trades",
		"Trades executed before confirmation cannot qualify by arriving after it")
	var model := _seed(1)
	var invalid_book := _quote(NOW - 100, 100.01, 85.0, 30.0)
	invalid_book.ask = invalid_book.bid
	_expect(not model.observe_okx_quote(invalid_book, NOW - 100)
		and model.evaluate(NOW).status == "okx_quote_delayed", "Invalid live BBO immediately vetoes the candidate")


func _seed(direction: int, local_move: float = 0.01, local_side: int = 0, book_side: int = 0,
		book_seen: int = NOW - 340, local_delay: int = 10) -> CrossVenueSignal:
	var model := CrossVenueSignal.new()
	for index in range(3):
		var received := NOW - 1_900 + index * 300
		model.observe_reference(_trade("ref-earlier-%d" % index, received, 100.0, direction, 1.0), received)
	for index in range(3):
		var received: int = [NOW - 720, NOW - 620, NOW - 300][index]
		var price: float = 100.0 + direction * [0.06, 0.07, 50.0][index]
		model.observe_reference(_trade("ref-recent-%d" % index, received, price, direction, 1.0), received)
	model.observe_okx_quote(_quote(NOW - 1_020, 100.0, 45.0, 45.0), NOW - 1_020)
	var book_direction := direction if book_side == 0 else book_side
	var bid_size := 90.0 if book_direction == 1 else 10.0
	var ask_size := 100.0 - bid_size
	model.observe_okx_quote(_quote(book_seen, 100.0 + direction * local_move, bid_size, ask_size), book_seen)
	model.observe_okx_trade(_trade("before-lead", NOW - 690, 100.0, -direction, 10.0, local_delay), NOW - 690)
	var flow_direction := direction if local_side == 0 else local_side
	model.observe_okx_trade(_trade("local-first", NOW - 450, 100.0, flow_direction, 0.75, local_delay), NOW - 450)
	model.observe_okx_trade(_trade("local-second", NOW - 390, 100.0, flow_direction, 0.80, local_delay), NOW - 390)
	return model


func _trade(id: String, received: int, price: float, side: int, size: float, delay: int = 10) -> Dictionary:
	return {"id": id, "ts": received - delay, "source": "live", "price": price, "size": size, "side": side}


func _quote(received: int, mid: float, bid_size: float, ask_size: float) -> Dictionary:
	return {"ts": received - 10, "source": "live", "bid": mid - 0.01, "ask": mid + 0.01,
		"bid_size": bid_size, "ask_size": ask_size}


func _expect(condition: bool, description: String) -> void:
	if not condition:
		_failures.append(description)
