extends SceneTree

const AppScene := preload("res://main.tscn")
const WatchList := preload("res://data/watch_list.gd")
const WatchMonitor := preload("res://data/watch_monitor.gd")
const WatchSignal := preload("res://data/watch_signal.gd")
const STOCK := {"provider": "alpaca", "symbol": "AAPL", "market": "stocks", "name": "苹果"}
const CRYPTO := {"provider": "okx", "symbol": "ANTHROPIC-USDT-SWAP", "market": "crypto", "name": "Anthropic 永续"}
const SHARE := {"provider": "ashare", "symbol": "600519.SH", "market": "stocks", "name": "贵州茅台"}

var _failures: Array[String] = []


class StoppedFeed extends Node:
	func stop() -> void:
		pass


class OfflineMonitor extends WatchMonitor:
	func _start(key: String, instrument: Dictionary) -> void:
		_active[key] = {"instrument": instrument, "signal_model": WatchSignal.new(),
			"feed": null, "foreground": false, "bindings": [], "status": "已停止",
			"cross_text": "测试参考行情", "cross_detail": ""}

	func _bind_local(_key: String, watch: Dictionary, viewed: Node) -> void:
		_unbind_local(watch)
		watch.foreground = is_instance_valid(viewed)
		if watch.foreground:
			watch.feed = viewed
		else:
			var feed := StoppedFeed.new()
			add_child(feed)
			watch.feed = feed


func _initialize() -> void:
	call_deferred("_run")


func _run() -> void:
	OS.unset_environment("APCA_API_KEY_ID")
	OS.unset_environment("APCA_API_SECRET_KEY")
	root.size = Vector2i(1060, 740)
	var local := "user://watch-navigation-%d-%d" % [OS.get_process_id(), Time.get_ticks_usec()]
	DirAccess.make_dir_recursive_absolute(local)
	await _check_app(local)
	await _check_evidence(local)
	for name: String in DirAccess.get_files_at(local):
		DirAccess.remove_absolute(local.path_join(name))
	DirAccess.remove_absolute(local)
	for failure: String in _failures:
		printerr(failure)
	if _failures.is_empty():
		print("Watch navigation passed: crypto stars, saved stock compatibility, replay isolation, popup, and live evidence admission")
	quit(0 if _failures.is_empty() else 1)


func _check_app(local: String) -> void:
	var favorites_path := local.path_join("favorites.cfg")
	var stock_replay := local.path_join("AAPL_2026-12-05.csv")
	var coin_replay := local.path_join("ANTHROPIC-USDT-SWAP_2026-12-05.csv")
	_write_replay(stock_replay)
	_write_replay(coin_replay)
	var app: Node = AppScene.instantiate()
	app._crypto_catalog_requested = true
	app.watch_monitor.free()
	var offline := OfflineMonitor.new()
	offline.evidence_path = local.path_join("app-evidence.cfg")
	app.watch_monitor = offline
	app.watch_list = WatchList.new(favorites_path)
	_expect(app.watch_list.add(STOCK) == OK, "Saved stock fixture")
	root.add_child(app)
	await process_frame
	var default_key := WatchList.key({"provider": "okx", "symbol": "BTC-USDT"})
	_expect(app._watch_button.text == "☆ 关注" and offline._active.keys() == [default_key]
		and not offline._active[default_key].notify,
		"A saved stock consumed background subscriptions or the visible watch count")
	app._apply_mode("demo", false)
	_expect(not app._section_star.visible, "Demo must hide the star for its synthetic symbol")
	app._apply_mode("replay", false)
	app._start_replay(stock_replay)
	_expect(not app._section_star.visible and app.chart.forecast_instrument == "AAPL",
		"Legacy stock CSV should still replay without exposing a stock watch action")
	app._start_replay(coin_replay)
	_expect(app._section_star.visible and app._section_star.text == "☆", "Crypto replay has its own star")
	app._section_star.pressed.emit()
	_expect(app._section_star.text == "★" and app.watch_list.has(CRYPTO), "Crypto replay saves its exact swap instrument")
	await process_frame
	_expect(offline._active.keys() == [WatchList.key(CRYPTO)] and app._watch_button.text == "★ 关注 1",
		"Only the crypto favorite may count or run in the background")
	var crypto_tracker: RefCounted = offline._active[WatchList.key(CRYPTO)].signal_model
	_expect(crypto_tracker.snapshot().is_empty(), "Chart replay must leave background evidence empty")
	var restored := WatchList.new(favorites_path).items()
	_expect(restored.size() == 2 and restored[0] == STOCK and WatchList.key(restored[1]) == WatchList.key(CRYPTO),
		"Restart can load cross-market favorites in order")
	app._apply_mode("demo", false)
	_expect(not app._section_star.visible and app.watch_list.items().size() == 2,
		"Demo hides its own star and preserves existing favorites")
	app._on_watch_alert({"title": "ANTHROPIC-USDT-SWAP · 5 秒方向提醒", "message": "看跌 · 历史验证命中率 72.0%"})
	_expect("ANTHROPIC-USDT-SWAP" in app.status_label.text and "看跌" in app.status_label.text,
		"Background alert identifies the correct market, symbol and direction")
	app._open_watch_popup()
	await process_frame
	await process_frame
	var rows: VBoxContainer = app._watch_rows
	var scroll: ScrollContainer = rows.get_parent()
	_expect(app._watch_popup.visible and rows.get_child_count() == 1 and scroll.size.y >= 56.0,
		"Favorites popup gives its list a usable scroll area at minimum window size")
	_expect(app.chart.get_global_rect().end.x <= 1060.0 and app.chart.get_global_rect().end.y <= 740.0,
		"Chart stays inside minimum-size viewport")
	var crypto_row: Button = rows.get_child(0).get_child(0).get_child(0)
	_expect(crypto_row.focus_mode != Control.FOCUS_NONE, "Favorites row supports keyboard focus")
	crypto_row.grab_focus()
	crypto_row.pressed.emit()
	_expect(not app._watch_popup.visible and WatchList.key(app.selected_instrument) == WatchList.key(CRYPTO)
		and app._section_star.text == "★",
		"Activating a crypto favorite restores its chart and selected star")
	await process_frame
	await process_frame
	_expect(app._cross_market_label.visible and app._cross_market_label.get_global_rect().end.x <= 1060.0
		and app.chart.get_global_rect().end.y <= 740.0,
		"Cross-market summary and the crypto chart stay inside the minimum window")
	app._stop_source()
	app.queue_free()
	await process_frame


func _check_evidence(local: String) -> void:
	var now := 1_799_000_000_000
	@warning_ignore("integer_division")
	now = now / WatchSignal.HORIZON_MS * WatchSignal.HORIZON_MS
	@warning_ignore("integer_division")
	var today := now / WatchSignal.DAY_MS
	var saved := {}
	for offset in range(1, 4):
		saved[str(today - offset)] = {"up": [39, 40]}
	var evidence := ConfigFile.new()
	var wrong := WatchList.key(CRYPTO)
	var exact := WatchList.key(STOCK)
	var legacy_path := local.path_join("legacy.cfg")
	evidence.set_value("bbo_spread_5s_v0", exact, saved)
	evidence.set_value(WatchSignal.PROFILE, wrong, saved)
	_expect(evidence.save(legacy_path) == OK, "Write legacy fixture")
	var monitor := WatchMonitor.new()
	monitor.evidence_path = legacy_path
	root.add_child(monitor)
	monitor.set_process(false)
	monitor.set_items([STOCK])
	var tracker: RefCounted = monitor._active[exact].signal_model
	_expect(tracker.snapshot().is_empty(), "Wrong instrument or obsolete profile must not qualify a watch")
	monitor.queue_free()
	await process_frame

	var current_path := local.path_join("current.cfg")
	evidence.set_value(WatchSignal.PROFILE, exact, saved)
	_expect(evidence.save(current_path) == OK, "Write current evidence fixture")
	monitor = WatchMonitor.new()
	monitor.evidence_path = current_path
	root.add_child(monitor)
	monitor.set_process(false)
	monitor.set_items([STOCK])
	tracker = monitor._active[exact].signal_model
	_expect(tracker.evidence("up", now).verified, "Current profile restores only the exact target evidence")
	var share_key := WatchList.key(SHARE)
	var share_tracker := WatchSignal.new()
	share_tracker.restore(saved)
	monitor._active[share_key] = {"instrument": SHARE, "signal_model": share_tracker, "status": "已停止"}
	monitor._on_quote(_quote(SHARE, now, "received", false), share_key)
	_expect(share_tracker.tick(now).is_empty() and share_tracker.snapshot() == saved
		and "仅关注" in monitor.details(SHARE, now), "Receipt-only A-share quotes cannot produce samples or alerts")
	monitor._on_quote(_quote(CRYPTO, now, "exchange", true), exact)
	_expect(tracker.tick(now).is_empty(), "A quote from another watched symbol never reaches the target tracker")
	monitor._on_quote(_quote(STOCK, now + WatchSignal.HORIZON_MS, "exchange", true), exact)
	_expect(not tracker.tick(now + WatchSignal.HORIZON_MS).is_empty(), "Fresh exchange-timed quote admits verified live candidate")
	monitor.queue_free()
	await process_frame


func _quote(instrument: Dictionary, stamp: int, basis: String, eligible: bool) -> Dictionary:
	return {"provider": instrument.provider, "symbol": instrument.symbol,
		"source": "alpaca_rest" if instrument.provider == "alpaca" else "live", "time_basis": basis,
		"inference_eligible": eligible, "ts": stamp, "received_ts": stamp, "bid": 100.0, "ask": 100.01,
		"bid_size": 100.0, "ask_size": 1.0}


func _write_replay(path: String) -> void:
	var file := FileAccess.open(path, FileAccess.WRITE)
	if file != null:
		file.store_string("ts,price,size,side,id\n1796428800000,100,3,buy,one\n1796428801000,100.1,2,sell,two\n")
		file.close()


func _expect(condition: bool, message: String) -> void:
	if not condition:
		_failures.append(message)
