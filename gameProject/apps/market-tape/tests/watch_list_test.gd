extends SceneTree

const WatchList := preload("res://data/watch_list.gd")
const WatchAlerts := preload("res://data/watch_alerts.gd")
const SHARE := {"provider": "ashare", "symbol": "600519.SH", "market": "stocks", "name": "贵州茅台"}
const STOCK := {"provider": "alpaca", "symbol": "BRK.B", "market": "stocks", "name": "伯克希尔 B"}
const SPOT := {"provider": "okx", "symbol": "BTC-USDT", "market": "crypto", "name": "比特币"}
const SWAP := {"provider": "okx", "symbol": "BTC-USDT-SWAP", "market": "crypto", "name": "比特币永续"}
const TOKENIZED := {"provider": "okx", "symbol": "XNVDA-USDT", "market": "okx_stocks", "name": "英伟达代币",
	"inst_type": "SPOT", "base_ccy": "XNVDA", "quote_ccy": "USDT", "kind": "stock_token", "underlying": "NVDA"}
const STOCK_SWAP := {"provider": "okx", "symbol": "NVDA-USDT-SWAP", "market": "okx_stocks", "name": "英伟达永续",
	"inst_type": "SWAP", "inst_family": "NVDA-USDT", "base_ccy": "NVDA", "quote_ccy": "USDT", "kind": "stock_swap"}
const STOCK_FUTURE := {"provider": "okx", "symbol": "AAPL-USD_UM_XPERP-310613", "market": "okx_stocks", "name": "苹果 X-Perp",
	"inst_type": "FUTURES", "inst_family": "AAPL-USD_UM_XPERP", "base_ccy": "AAPL", "quote_ccy": "USD",
	"kind": "stock_futures", "exp_time": 1_939_104_000_000}
const OPTION := {"provider": "okx", "symbol": "ETH-USD_UM-261225-3000.5-P", "market": "options", "name": "以太坊看跌",
	"inst_type": "OPTION", "inst_family": "ETH-USD_UM", "base_ccy": "ETH", "quote_ccy": "USD",
	"kind": "option", "exp_time": 1_798_185_600_000, "strike": 3000.5, "opt_type": "P"}
const COIN_OPTION := {"provider": "okx", "symbol": "ETH-USD-261225-3000.5-P", "market": "options", "name": "以太坊币本位看跌",
	"inst_type": "OPTION", "inst_family": "ETH-USD", "base_ccy": "ETH", "quote_ccy": "ETH",
	"kind": "option", "exp_time": 1_798_185_600_000, "strike": 3000.5, "opt_type": "P"}

var _events: Array[Dictionary] = []
var _desktop: Array[Array] = []
var _changes := 0


func _initialize() -> void:
	var path := "user://watch-list-test-%d-%d.cfg" % [OS.get_process_id(), Time.get_ticks_usec()]
	var favorites_result := _favorites(path)
	if FileAccess.file_exists(path):
		DirAccess.remove_absolute(path)
	var seed_result := _defaults(path)
	if FileAccess.file_exists(path):
		DirAccess.remove_absolute(path)
	var okx_result := _okx_products(path)
	if FileAccess.file_exists(path):
		DirAccess.remove_absolute(path)
	if not favorites_result or not seed_result or not okx_result or not _alerts():
		quit(1)
		return
	print("Favorites and watch alerts passed: persistence, verified gates, cooldown, and delivery")
	quit(0)


func _favorites(path: String) -> bool:
	var favorites := WatchList.new(path)
	favorites.changed.connect(func() -> void: _changes += 1)
	if not _expect(favorites.last_error == OK and favorites.items().is_empty(), "Missing config initializes empty"):
		return false
	for instrument: Dictionary in [SHARE, SPOT, STOCK, SWAP]:
		if not _expect(favorites.add(instrument) == OK, "Add each favorite in catalog order"):
			return false
	if not _expect(favorites.add({"provider": "ashare", "symbol": "sh.600519"}) == OK
			and favorites.has({"provider": "ALPACA", "symbol": "brk-b"}) and _changes == 4,
			"Aliases match canonical favorites without a duplicate change"):
		return false
	if not _expect(favorites.items() == [SHARE, SPOT, STOCK, SWAP]
			and WatchList.new(path).items() == [SHARE, SPOT, STOCK, SWAP], "Reload preserves exact instrument records and order"):
		return false
	var snapshot := favorites.items()
	snapshot[0].name = "Changed externally"
	if not _expect(favorites.items()[0] == SHARE, "Readers cannot mutate persisted records"):
		return false
	if not _expect(favorites.toggle(SPOT) == OK and not favorites.has(SPOT) and favorites.has(SWAP)
			and favorites.remove(STOCK) == OK and _changes == 6,
			"Unstarring spot preserves the separate swap and updates persistence"):
		return false
	if not _expect(WatchList.new(path).items() == [SHARE, SWAP], "Removed favorites remain absent on reload"):
		return false
	var unavailable := WatchList.new(path + "/missing.cfg")
	return _expect(unavailable.add(SHARE) != OK and unavailable.items().is_empty(),
		"A failed local write leaves the public list unchanged")


func _defaults(path: String) -> bool:
	var defaults: Array[Dictionary] = [SPOT, SWAP, SPOT]
	var initial := WatchList.new(path)
	if not _expect(initial.seed_defaults(defaults) == OK and initial.items() == [SPOT, SWAP],
			"Default instruments are saved once, in order, and deduplicated"):
		return false
	var reloaded := WatchList.new(path)
	var changed_defaults: Array[Dictionary] = [SHARE]
	if not _expect(reloaded.seed_defaults(changed_defaults) == OK and reloaded.items() == [SPOT, SWAP],
			"An existing customized list is preserved"):
		return false
	reloaded.remove(SPOT)
	reloaded.remove(SWAP)
	var cleared := WatchList.new(path)
	if not _expect(cleared.seed_defaults(defaults) == OK and cleared.items().is_empty(),
			"An intentionally empty list must remain empty after restart"):
		return false
	var config := FileAccess.open(path, FileAccess.WRITE)
	config.store_string("malformed favorites")
	config.close()
	var corrupt := WatchList.new(path)
	return _expect(corrupt.seed_defaults(defaults) != OK and FileAccess.get_file_as_string(path) == "malformed favorites",
		"An unreadable favorites config must not be replaced with defaults")


func _okx_products(path: String) -> bool:
	var original := ConfigFile.new()
	original.set_value("favorites", "instruments", [SHARE, SPOT, SWAP])
	if not _expect(original.save(path) == OK, "Write a legacy favorites file"):
		return false
	var favorites := WatchList.new(path)
	var listed: Array[Dictionary] = [TOKENIZED, STOCK_SWAP, STOCK_FUTURE, OPTION, COIN_OPTION]
	for instrument: Dictionary in listed:
		if not _expect(favorites.add(instrument) == OK, "Favorite supported OKX product " + instrument.symbol):
			return false
	var expected := [SHARE, SPOT, SWAP] + listed
	var reloaded := WatchList.new(path)
	if not _expect(reloaded.last_error == OK and reloaded.items() == expected,
			"Reload preserves legacy items and OKX product metadata including the option premium currency"):
		return false
	if not _expect(WatchList.key(OPTION) == "okx:ETH-USD_UM-261225-3000.5-P"
			and WatchList.key(COIN_OPTION) == "okx:ETH-USD-261225-3000.5-P"
			and WatchList.key({"provider": "okx", "symbol": "btc_usdt_swap"}) == WatchList.key(SWAP),
			"Canonical watch keys keep linear and inverse contracts distinct and preserve legacy aliases"):
		return false
	var wrong_market := OPTION.merged({"market": "crypto"}, true)
	var wrong_type := STOCK_SWAP.merged({"inst_type": "SPOT"}, true)
	var wrong_side := OPTION.merged({"opt_type": "C"}, true)
	var bad_id := OPTION.merged({"symbol": "ETH-USD_UM-261225-3000.5-X"}, true)
	for instrument: Dictionary in [wrong_market, wrong_type, wrong_side, bad_id]:
		if not _expect(reloaded.add(instrument) == ERR_INVALID_PARAMETER, "Reject malformed OKX favorite"):
			return false
	if not _expect(reloaded.items() == expected and reloaded.remove(OPTION) == OK,
			"Invalid input leaves the saved list intact and options can be unstarred"):
		return false
	var updated := WatchList.new(path)
	return _expect(not updated.has(OPTION) and updated.has(COIN_OPTION) and updated.has(STOCK_FUTURE),
		"Removing a linear option does not remove the coin-margined option or stock future")


func _alerts() -> bool:
	var router := WatchAlerts.new([], false, func(title: String, message: String) -> void: _desktop.append([title, message]))
	router.alert_received.connect(func(event: Dictionary) -> void: _events.append(event))
	var now := 1_799_000_000_000
	var candidate := _candidate(now)
	var profile := _profile("up")
	var missing_evidence := profile.duplicate()
	missing_evidence.n = 95
	var below_target := profile.duplicate()
	below_target.hit_rate = 0.79
	if not _expect(not router.try_publish(SPOT, candidate, now) and not router.install_verified(SPOT, missing_evidence),
			"Default router denies candidates and requires sufficient validation"):
		return false
	if not _expect(not router.install_verified(SPOT, below_target), "Validation below 80 percent cannot register an alert"):
		return false
	if not _expect(router.install_verified(SPOT, profile) and router.install_verified(SPOT, _profile("down")),
			"Trusted verification registers independent directions for the instrument"):
		return false
	if not _expect(not router.try_publish(SWAP, candidate, now)
			and not router.try_publish(SPOT, _candidate(now, "replay"), now)
			and not router.try_publish(SPOT, _candidate(now - 3_000), now)
			and not router.try_publish(SPOT, _candidate(now + 1), now),
			"Exact instrument, live source, and fresh origin are mandatory"):
		return false
	var invalid_book := _candidate(now)
	invalid_book.ask = invalid_book.bid
	var wrong_duration := _candidate(now)
	wrong_duration.horizon_seconds = 10
	if not _expect(not router.try_publish(SPOT, invalid_book, now) and not router.try_publish(SPOT, wrong_duration, now),
			"Reject invalid prices and an unvalidated horizon"):
		return false
	if not _expect(router.try_publish(SPOT, candidate, now) and _events.size() == 1 and _desktop.size() == 1
			and _events[0].symbol == SPOT.symbol and _events[0].direction == "up"
			and _events[0].n == 200 and _desktop[0] == [_events[0].title, _events[0].message],
			"One admissible candidate reaches the UI and the local desktop route"):
		return false
	if not _expect(not router.try_publish(SPOT, candidate, now + 500)
			and not router.try_publish(SPOT, _candidate(now + 100, "live", "down"), now + 100),
			"Duplicate quote origin and opposite-side repeat are suppressed per instrument"):
		return false
	if not _expect(router.install_verified(SWAP, profile) and router.try_publish(SWAP, _candidate(now + 100), now + 100),
			"A separate watched instrument has its own cooldown"):
		return false
	router.revoke(SPOT, profile.id, "up")
	return _expect(not router.try_publish(SPOT, _candidate(now + 500), now + 500)
		and router.try_publish(SPOT, _candidate(now + 500, "live", "down"), now + 500)
		and _events.size() == 3 and _desktop.size() == 3, "Revocation immediately disables only the specified direction")


func _profile(direction: String) -> Dictionary:
	return {"id": "test-only", "direction": direction, "horizon_seconds": 5, "n": 200, "days": 4,
		"hit_rate": 0.84, "lower_bound": 0.78, "cooldown_ms": 300}


func _candidate(timestamp: int, source: String = "live", direction: String = "up") -> Dictionary:
	return {"profile_id": "test-only", "source": source, "direction": direction, "horizon_seconds": 5,
		"ts": timestamp, "bid": 100.0, "ask": 100.01}


func _expect(condition: bool, message: String) -> bool:
	if not condition:
		push_error(message)
	return condition
