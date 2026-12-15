extends SceneTree

const DemoFeed := preload("res://data/demo_feed.gd")
const ReplayFeed := preload("res://data/replay_feed.gd")

var _failures: int = 0


func _initialize() -> void:
	_test_demo()
	_test_replay()
	quit(_failures)


func _test_demo() -> void:
	var feed := DemoFeed.new()
	var trades: Array[Dictionary] = []
	var quotes: Array[Dictionary] = []
	var reports: Array[Dictionary] = []
	feed.trade_received.connect(func(trade: Dictionary) -> void: trades.append(trade))
	feed.quote_received.connect(func(quote: Dictionary) -> void: quotes.append(quote))
	feed.history_completed.connect(func(info: Dictionary) -> void: reports.append(info))
	feed.start()
	for _frame in range(40):
		if not reports.is_empty():
			break
		feed._process(0.0)
	_expect(reports.size() == 1, "demo reports one history completion")
	_expect(trades.size() >= 7000 and trades.size() <= 20_000, "demo seeds multiple sessions of trades")
	if trades.is_empty():
		feed.free()
		return
	var first_trade: Dictionary = trades.front().duplicate()
	var previous_time := int(trades.front().ts)
	var gaps := 0
	var sides := {}
	for trade in trades:
		var timestamp := int(trade.ts)
		_expect(timestamp >= previous_time, "demo trades are chronological")
		if timestamp - previous_time > 3_600_000:
			gaps += 1
		sides[trade.side] = true
		previous_time = timestamp
	_expect(gaps == 3 and sides.size() == 3, "demo models session gaps and all trade directions")
	_expect(quotes.size() > 200 and quotes.back().ts == previous_time, "demo supplies current quotes")
	var last_history_size := trades.size()
	var last_history_time := int(trades.back().ts)
	feed._process(3.0)
	_expect(trades.size() > last_history_size and int(trades.back().ts) > last_history_time, "demo continues live")
	var last_live_size := trades.size()
	feed.stop()
	feed._process(3.0)
	_expect(trades.size() == last_live_size, "stopped demo is silent")
	trades.clear()
	feed.start()
	feed._process(0.0)
	_expect(trades.size() > 0 and trades.front() == first_trade, "demo can restart deterministically")
	feed.free()


func _test_replay() -> void:
	var path := "user://market-feed-test-%d.csv" % Time.get_ticks_usec()
	var header := "\ufeffts,price,size,side,id\n"
	_write(path, header + (
		"1760000004000,23.8,100,buy,e\n" +
		"1760000001000,23.4,450,-1,b\n" +
		"1760000000000,23.5,150,unknown,a\n" +
		"1760000001000,23.5,50,+1,c\n" +
		"1760000003000,23.7,100,1,d\n" +
		"1760000001000,23.4,450,sell,b\n" +
		"1760100004000,24.6,80,0,f\n"
	))
	var feed := ReplayFeed.new()
	var trades: Array[Dictionary] = []
	var reports: Array[Dictionary] = []
	var statuses: Array[String] = []
	feed.trade_received.connect(func(trade: Dictionary) -> void: trades.append(trade))
	feed.history_completed.connect(func(info: Dictionary) -> void: reports.append(info))
	feed.status_changed.connect(func(message: String) -> void: statuses.append(message))
	feed.start(path)
	feed._process(0.0)
	feed._process(0.0)
	_expect(reports.size() == 1 and reports[0].succeeded and reports[0].total_count == 6, "CSV reports normalized history")
	var ids := trades.map(func(trade: Dictionary) -> String: return trade.id)
	_expect(ids == ["a", "b", "c", "d"], "CSV sorts stably and deduplicates equivalent trades")
	feed.set_paused(true)
	feed._process(4.0)
	_expect(feed.is_paused() and trades.size() == 4, "paused replay retains the next trade")
	feed.set_speed(10.0)
	feed.set_paused(false)
	feed._process(0.104)
	_expect(trades.size() == 5 and trades.back().id == "e", "replay adopts speed changes")
	feed._process(1.0)
	_expect(trades.size() == 5, "long inactivity still has a short wall-clock gap")
	feed._process(1.0)
	_expect(trades.size() == 6 and trades.back().ts == 1760100004000, "long gaps preserve original event time")
	_expect(statuses.back().contains("结束"), "replay reports the end")

	trades.clear()
	reports.clear()
	_write(path, header + "1760000000000,23.5,150,unknown,a\n1760000000000,25,150,unknown,a\n")
	feed.start(path)
	feed._process(0.0)
	_expect(trades.is_empty() and reports.size() == 1 and not reports[0].succeeded, "conflicting CSV IDs cause a visible failure before emission")
	DirAccess.remove_absolute(ProjectSettings.globalize_path(path))
	feed.free()


func _write(path: String, contents: String) -> void:
	var file := FileAccess.open(path, FileAccess.WRITE)
	file.store_string(contents)
	file.close()


func _expect(condition: bool, description: String) -> void:
	if not condition:
		_failures += 1
		printerr("FAIL: ", description)
