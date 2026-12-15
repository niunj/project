extends SceneTree

const AppScene := preload("res://main.tscn")
const TrendAnalysis := preload("res://data/trend_analysis.gd")
const Catalog := preload("res://data/instrument_catalog.gd")
const BASE_TIME := 1_790_000_000_000

var _app
var _failures: Array[String] = []


func _initialize() -> void:
	call_deferred("_run")


func _run() -> void:
	OS.unset_environment("APCA_API_KEY_ID")
	OS.unset_environment("APCA_API_SECRET_KEY")
	_app = AppScene.instantiate()
	root.add_child(_app)
	_check_navigation()
	_check_okx_product_tabs()
	for arg in OS.get_cmdline_user_args():
		if arg.begins_with("--replay="):
			await _check_real_replay(arg.trim_prefix("--replay="))
		elif arg == "--live-okx":
			await _check_live_okx("BTC-USDT")
		elif arg.begins_with("--live-okx="):
			await _check_live_okx(arg.trim_prefix("--live-okx="))
	_app._reset_market_catalog()
	_app._stop_source()
	_app.queue_free()
	await process_frame
	await process_frame
	for failure in _failures:
		printerr(failure)
	if _failures.is_empty():
		print("Market navigation, selection and requested replay or live checks passed")
	quit(0 if _failures.is_empty() else 1)


func _check_navigation() -> void:
	_expect(_app.mode == "live" and _app.selected_instrument.get("symbol") == "BTC-USDT"
		and _app.selected_instrument.get("provider") == "okx", "The default chart must be live OKX BTC-USDT")
	_expect(_has_result(_app.visible_instruments, "BTC-USDT") and not _has_result(_app.visible_instruments, "AAPL"),
		"the browser did not start with crypto-only popular instruments")
	_expect(_has_button(_app, "虚拟币") and _has_button(_app, "股票") and _has_button(_app, "期权"),
		"The OKX catalog must have three product tabs")
	_app._apply_mode("replay")
	_app.search_input.text = "贵州茅台"
	_app.search_input.text_changed.emit(_app.search_input.text)
	_expect(_app.visible_instruments.is_empty(), "Crypto search exposed a hidden A-share ticker")
	for index in range(110):
		var price := 50.0 + index * 0.01
		_app.model.add_trade({"ts": BASE_TIME + index * 15_000, "price": price,
			"size": 100.0, "side": 1, "id": "seed-%d" % index})
	_app.model.add_quote({"ts": BASE_TIME + 100, "bid": 49.99, "ask": 50.01,
		"bid_size": 10.0, "ask_size": 20.0})
	_app.chart.refresh()
	var previous_trade: Dictionary = _app.model.latest_trade()
	var previous_quote: Dictionary = _app.model.latest_quote
	_app.search_input.text = ""
	_app.search_input.text_changed.emit("")
	_expect(_has_result(_app.visible_instruments, "BTC-USDT"), "Clearing search did not restore popular crypto pairs")
	_expect(_app.model.latest_trade() == previous_trade and _app.model.latest_quote == previous_quote,
		"browsing another result cleared the current tape")
	_app.search_input.text = "比特币"
	_app.search_input.text_changed.emit(_app.search_input.text)
	_expect(_has_result(_app.visible_instruments, "BTC-USDT"),
		"typing a currency name did not reveal its spot pair")
	_app.search_input.text = "@@ invalid ticker ?"
	_app._submit_instrument_search(_app.search_input.text)
	_expect(_app.model.latest_trade() == previous_trade and _app.model.latest_quote == previous_quote,
		"invalid search cleared the selected chart")
	_app.search_input.text = "ANTHROPICUSDT"
	_app.search_input.text_changed.emit(_app.search_input.text)
	_expect(_has_result(_app.visible_instruments, "ANTHROPIC-USDT-SWAP"), "Crypto search did not reveal the OKX perpetual")
	_app._submit_instrument_search(_app.search_input.text)
	var selected: Dictionary = _app.selected_instrument
	_expect(selected.get("symbol") == "ANTHROPIC-USDT-SWAP" and selected.get("provider") == "okx",
		"submitting a valid ticker did not select its canonical symbol and provider")
	_expect(_app.mode == "live" and _app.model.latest_trade().is_empty() and _app.model.latest_quote.is_empty(),
		"changing instrument left an old trade or quote visible")
	_app.set_cross_market_status("BTC-USDT", "旧报价")
	_expect("旧报价" not in _app._cross_market_label.text, "A late update from a previously selected symbol was shown")
	_app.set_cross_market_status(selected.symbol, "等待外部报价", "跨市场测试详情")
	_expect(_app._cross_market_label.visible and "等待外部报价" in _app._cross_market_label.text
		and _app._cross_market_label.tooltip_text == "跨市场测试详情", "Selected cross-market status was not rendered")
	_app._connect_button_pressed()
	_expect("等待连接" in _app._cross_market_label.text, "Disconnect did not clear the cross-market status")
	_app._apply_mode("replay")
	_expect(not _app._cross_market_label.visible, "A live cross-market status was shown in replay")


func _check_okx_product_tabs() -> void:
	var stock := "NVDA-USDT-SWAP"
	var option := "BTC-USD_UM-310613-50000-C"
	_app.catalog.set_instruments({"code": "0", "data": [
		{"instId": stock, "instType": "SWAP", "state": "live", "instFamily": "NVDA-USDT", "instCategory": "3"},
		{"instId": "XAU-USDT-SWAP", "instType": "SWAP", "state": "live", "instCategory": "4"},
	]}, {"inst_type": "SWAP"})
	_app.catalog.set_instruments({"code": "0", "data": [
		{"instId": option, "instType": "OPTION", "state": "live", "instFamily": "BTC-USD_UM",
			"ctType": "linear", "settleCcy": "USD", "optType": "C", "stk": "50000", "expTime": "1939104000000"},
	]}, {"inst_type": "OPTION", "inst_family": "BTC-USD_UM"})
	_app._select_horizon(_app._projection_selector.get_item_index(10), _app._projection_selector)
	_app._projection_selector.select(_app._projection_selector.get_item_index(10))
	_app._market_buttons[Catalog.OKX_STOCKS].pressed.emit()
	_expect(_app.selected_instrument.get("symbol") == stock and _app.selected_instrument.get("provider") == "okx",
		"Stock tab did not select an exact OKX stock contract")
	_expect(not _has_result(_app.visible_instruments, "BTC-USDT") and not _has_result(_app.visible_instruments, "XAU-USDT-SWAP")
		and _app.catalog.search(Catalog.OKX_STOCKS, "贵州茅台").is_empty(), "Non-equity products appeared in the OKX stock tab")
	_check_nvda_paper_pilot()
	_app._market_buttons[Catalog.OPTIONS].pressed.emit()
	_expect(_app.selected_instrument.get("symbol") == option and _app.chart.price_unit == "USD"
		and "看涨" in _app.section_name.text and "50000" in _app.section_name.text,
		"The option tab lost the exact contract, premium currency, side, or strike")
	_expect(not _app._pilot_bar.visible and not _app._pilot_horizon_selector.visible
		and _app._projection_selector.visible and _app.chart.forecast_seconds == 600,
		"Leaving NVDA did not hide the pilot and restore the existing prediction selection")
	_app._on_okx_connection_health({"trade": {"state": "online", "has_data": false},
		"quote": {"state": "online", "has_data": true}}, _app.source)
	_expect(_app._has_live_option_book() and not _app._has_live_okx_trades() and "实时盘口" in _app.mode_label.text,
		"An open option book with sparse executions must show realtime quotes separately from live trades")
	_app._toggle_watch(_app.selected_instrument)
	_expect(_app.watch_list.has(_app.selected_instrument) and "观察行情" in _app.watch_monitor.details(_app.selected_instrument),
		"The option watch must retain the contract without inheriting signal verification")
	_app._toggle_watch(_app.selected_instrument)
	_app._market_buttons[Catalog.OKX_STOCKS].pressed.emit()
	_expect(_app.selected_instrument.get("symbol") == stock, "Returning to stocks lost the last selection")
	_app._reset_market_catalog()
	_app._market_buttons[Catalog.CRYPTO].pressed.emit()
	_app._select_instrument(_app.catalog.search(Catalog.CRYPTO, "BTC-USDT").front())


func _check_nvda_paper_pilot() -> void:
	_expect(_app._pilot_bar.visible and _app._pilot_horizon_selector.visible
		and not _app._projection_selector.visible and _app.chart.forecast_seconds == 300,
		"NVDA did not display the 5-minute direction observation by default")
	_app._on_okx_connection_health({"trade": {"state": "online", "has_data": false},
		"quote": {"state": "online", "has_data": true}}, _app.source)
	_expect(_app._pilot_has_live_book() and not _app._has_live_okx_trades(),
		"NVDA authoritative quotes were discarded while awaiting new trades")
	_check_nvda_fast_direction()
	var selector: OptionButton = _app._pilot_horizon_selector
	selector.select(selector.get_item_index(900))
	selector.item_selected.emit(selector.selected)
	_expect(_app.chart.forecast_seconds == 900 and "15 分钟纸面" in _app._pilot_status.text,
		"The existing 15-minute paper pilot is not reachable from the duration selector")
	_app._pilot_snapshot = {"state": "candidate", "direction": "up", "validation_status": "passed",
		"expiry_ts": roundi(Time.get_unix_time_from_system() * 1000.0) + 900_000,
		"gross_edge_bp": 12.0, "cost_bp": 8.5, "net_edge_bp": 3.5}
	_app._paint_trading_pilot()
	_expect("候选向上" in _app._pilot_status.text and "有效至" in _app._pilot_expiry.text
		and "8.50 bp" in _app._pilot_bar.tooltip_text and "+3.50 bp" in _app._pilot_bar.tooltip_text,
		"A current candidate did not describe direction, estimated cost, net edge, and expiry")
	_app.chart.following = false
	_app._paint_trading_pilot()
	_expect("回到最新" in _app._pilot_status.text and not _app._pilot_expiry.visible,
		"A current candidate was shown over historical prices")
	_app.chart.follow_latest()
	_app._pilot_snapshot.expiry_ts = 1
	_app._paint_trading_pilot()
	_expect("已到期" in _app._pilot_status.text and not _app._pilot_expiry.visible,
		"Expired candidate still displayed a direction")
	_app._on_okx_connection_health({"quote": {"state": "retrying", "has_data": false}}, _app.source)
	_expect(_app._pilot_snapshot.is_empty() and "等待实时盘口" in _app._pilot_status.text,
		"A quote disconnect did not invalidate the current pilot")


func _check_nvda_fast_direction() -> void:
	var now_ms := roundi(Time.get_unix_time_from_system() * 1000.0)
	_app._fast_snapshot = {"state": "candidate", "direction": "up", "validation_status": "failed",
		"origin_ts": now_ms, "expiry_ts": now_ms + 20_000, "validation_days": 4,
		"validation_count": 36, "validation_accuracy": 0.52, "validation_win_rate": 0.33,
		"validation_net_bp": -6.0, "gross_edge_bp": 13.5, "cost_bp": 10.0, "net_edge_bp": 3.5}
	_app._paint_trading_pilot()
	_expect("仅研究" in _app._pilot_status.text and "向上" not in _app._pilot_status.text
		and "36 笔" in _app._pilot_bar.tooltip_text and "扣费盈利 33.0%" in _app._pilot_bar.tooltip_text
		and not _app._pilot_expiry.visible, "Unvalidated short direction was shown or its evidence was hidden")
	var selector: OptionButton = _app._pilot_horizon_selector
	selector.select(selector.get_item_index(600))
	selector.item_selected.emit(selector.selected)
	_expect(_app.chart.forecast_seconds == 600 and "10 分钟方向" in _app._pilot_status.text,
		"The 10-minute option did not update the same chart")
	_app._fast_snapshot = {"state": "candidate", "direction": "down", "validation_status": "passed",
		"origin_ts": now_ms, "expiry_ts": now_ms + 20_000,
		"gross_edge_bp": 18.0, "cost_bp": 12.0, "net_edge_bp": 6.0}
	_app._paint_trading_pilot()
	_expect("候选向下" in _app._pilot_status.text and "有效至" in _app._pilot_expiry.text
		and "估计成本 12.00 bp" in _app._pilot_bar.tooltip_text,
		"Validated short direction omitted its expiry or estimated cost")
	_app.chart.following = false
	_app._paint_trading_pilot()
	_expect("回到最新" in _app._pilot_status.text and not _app._pilot_expiry.visible,
		"Short live direction was shown while viewing history")
	_app.chart.follow_latest()
	_app._fast_snapshot.expiry_ts = 1
	_app._paint_trading_pilot()
	_expect("已到期" in _app._pilot_status.text and not _app._pilot_expiry.visible,
		"Expired short direction was still presented as active")


func _check_real_replay(path: String) -> void:
	var failure_prefix := path.get_file() + ": "
	_app._apply_mode("replay")
	_app.replay_speed.select(_app.replay_speed.get_item_index(1000))
	_app._start_replay(path)
	var deadline := Time.get_ticks_msec() + 30_000
	while _app._history_info.is_empty() and Time.get_ticks_msec() < deadline:
		await process_frame
	var info: Dictionary = _app._history_info
	if not bool(info.get("succeeded", false)):
		_failures.append(failure_prefix + "CSV did not load")
		return
	var prefix_end: int = int(info.last_ts) - 5_000
	var prefix_trend := _trend_at(prefix_end)
	_expect(prefix_trend.get("direction") in ["up", "down", "range"],
		failure_prefix + "recognized prefix could not be used for observed trend")
	while not _app._replay_finished and Time.get_ticks_msec() < deadline:
		await process_frame
	_app.chart.interval_ms = 0
	_app.chart.forecast_seconds = 900
	_app.chart.follow_latest()
	var frame: Dictionary = _app.chart.frame
	var value: Variant = _app.chart.get("observed_trend")
	if not value is Dictionary:
		_failures.append(failure_prefix + "chart has no observed-trend model")
		return
	var trend: Dictionary = value
	_expect(_app._replay_finished and frame.get("count") == info.total_count,
		failure_prefix + "total chart executions did not match the replay")
	_expect(_app.model.bounds().start_ts == info.first_ts
			and _app.model.latest_trade().ts >= info.last_ts,
		failure_prefix + "timestamps left from another instrument or history did not advance")
	_expect(trend.get("direction") in ["up", "down", "range"] and int(trend.get("sample_count", 0)) > 0,
		failure_prefix + "chart has no observed trend for an active tape")
	_expect(_app.trend_value.text == trend.get("label"), failure_prefix + "trend label was not rendered")
	_expect(prefix_trend == _trend_at(prefix_end),
		failure_prefix + "later executions changed a previously observed trend")
	var scenario: Array = _app.chart.scenario.get("points", [])
	_expect(not scenario.is_empty() and _is_neutral_scenario(scenario),
		failure_prefix + "future midpoint was not the validated latest-price baseline")
	_app.chart.following = false
	_app.chart._right_ts = prefix_end
	_app.chart.refresh()
	var historical_trend: Dictionary = _app.chart.observed_trend
	_expect(int(historical_trend.get("anchor_ts", 0)) <= prefix_end and historical_trend.get("sample_count", 0) > 0
		and _app.chart.scenario.is_empty(), failure_prefix + "panning did not use trend data at its historical cutoff")
	_expect("历史" in _app.trend_detail.text,
		failure_prefix + "past-window trend readout lacks the historical label")
	_app.chart.follow_latest()
	print("%s %d records, trend %s, prefix %s, all-history grid %d"
		% [path.get_file(), int(info.total_count), trend.get("direction", "missing"),
			prefix_trend.get("direction", "missing"), int(frame.get("count", 0))])


func _trend_at(cutoff: int) -> Dictionary:
	return TrendAnalysis.analyze(_app.model.trades, cutoff, 900)


func _check_live_okx(pair: String) -> void:
	OS.set_environment("MARKET_TAPE_OKX_REGION", "global")
	OS.set_environment("MARKET_TAPE_OKX_HISTORY_MINUTES", "1")
	_app.search_input.text = pair.replace("-", "").to_lower()
	_app._submit_instrument_search(_app.search_input.text)
	_expect(_app.selected_instrument.get("symbol") == pair and _app.selected_instrument.get("provider") == "okx",
		"live search did not route the normalized crypto symbol to OKX")
	var deadline := Time.get_ticks_msec() + 65_000
	while Time.get_ticks_msec() < deadline:
		if _app._history_info.get("ok", false) and _app._history_info.get("count", 0) > 0 \
				and not _app.model.latest_quote.is_empty() and _app.model.latest_trade().get("source") == "live":
			break
		await create_timer(0.1).timeout
	_expect(_app._history_info.get("ok", false) and _app._history_info.get("count", 0) > 0,
		"official OKX connection did not backfill historical executions through the app")
	_expect(not _app.model.latest_quote.is_empty() and _app.model.latest_trade().get("source") == "live",
		"official OKX connection did not deliver a live trade and best prices through the app")
	_expect(str(_app.model.latest_trade().get("id", "")).begins_with("OKX:%s:" % pair),
		"crypto switch left executions from an old subscription")
	_expect(_app.chart.price_unit == pair.get_slice("-", 1) and _app.chart.amount_unit == pair.get_slice("-", 0),
		"OKX units were not shown on the chart")
	print("%s app live: %d executions, %d backfilled, %s"
		% [pair, _app.model.trades.size(), int(_app._history_info.get("count", 0)), _app.status_label.text])


func _has_result(items: Array, symbol: String) -> bool:
	return items.any(func(row: Dictionary) -> bool: return row.get("symbol") == symbol)


func _has_button(node: Node, label: String) -> bool:
	if node is Button and node.text == label and node.visible:
		return true
	for child: Node in node.get_children():
		if _has_button(child, label):
			return true
	return false


func _is_neutral_scenario(points: Array) -> bool:
	for point in points:
		if not is_equal_approx(float(point.mid), float(points[0].mid)):
			return false
	return true


func _expect(condition: bool, message: String) -> void:
	if not condition:
		_failures.append(message)
