extends RefCounted

signal changed

const OKXFeed := preload("res://data/okx_feed.gd")
const DEFAULT_PATH := "user://watch_list.cfg"
const MARKET_BY_PROVIDER := {"ashare": "stocks", "alpaca": "stocks"}
const OKX_MARKETS := ["crypto", "okx_stocks", "options"]
const OKX_TEXT_FIELDS := ["inst_family", "base_ccy", "quote_ccy", "kind", "underlying", "opt_type"]

static var _ashare_prefix := RegEx.create_from_string("^(SH|SZ)\\.([0-9]{6})$")
static var _ashare_symbol := RegEx.create_from_string("^[0-9]{6}\\.(SH|SZ)$")
static var _alpaca_symbol := RegEx.create_from_string("^[A-Z][A-Z0-9]{0,5}(\\.[A-Z0-9]{1,5})?$")
static var _legacy_okx_symbol := RegEx.create_from_string("^[A-Z0-9]{1,20}-[A-Z0-9]{1,20}(-SWAP)?$")

var last_error: Error = OK
var _path: String
var _instruments: Array[Dictionary] = []
var _initial_seed_available := false


func _init(path: String = DEFAULT_PATH) -> void:
	_path = path
	_load()


static func key(instrument: Dictionary) -> String:
	var provider := str(instrument.get("provider", "")).strip_edges().to_lower()
	var symbol := _canonical_symbol(provider, str(instrument.get("symbol", "")))
	return "" if symbol.is_empty() else provider + ":" + symbol


func items() -> Array[Dictionary]:
	return _instruments.duplicate(true)


func has(instrument: Dictionary) -> bool:
	return _index(key(instrument)) >= 0


func seed_defaults(instruments: Array[Dictionary]) -> Error:
	if not _initial_seed_available:
		return last_error
	if FileAccess.file_exists(_path):
		_load()
		if last_error == OK:
			changed.emit()
		return last_error
	var defaults: Array[Dictionary] = []
	var collected := {}
	for instrument: Dictionary in instruments:
		var record := _record(instrument)
		if record.is_empty():
			last_error = ERR_INVALID_PARAMETER
			return last_error
		var instrument_key := key(record)
		if not collected.has(instrument_key):
			defaults.append(record)
			collected[instrument_key] = true
	return _save(defaults) if not defaults.is_empty() else OK


func add(instrument: Dictionary) -> Error:
	var record := _record(instrument)
	if record.is_empty():
		last_error = ERR_INVALID_PARAMETER
		return last_error
	if has(record):
		last_error = OK
		return last_error
	var updated := _instruments.duplicate()
	updated.append(record)
	return _save(updated)


func remove(instrument: Dictionary) -> Error:
	var instrument_key := key(instrument)
	if instrument_key.is_empty():
		last_error = ERR_INVALID_PARAMETER
		return last_error
	var index := _index(instrument_key)
	if index == -1:
		last_error = OK
		return last_error
	var updated := _instruments.duplicate()
	updated.remove_at(index)
	return _save(updated)


func toggle(instrument: Dictionary) -> Error:
	return remove(instrument) if has(instrument) else add(instrument)


func _index(instrument_key: String) -> int:
	if instrument_key.is_empty():
		return -1
	for index: int in _instruments.size():
		if key(_instruments[index]) == instrument_key:
			return index
	return -1


func _load() -> void:
	var config := ConfigFile.new()
	last_error = config.load(_path)
	_initial_seed_available = last_error == ERR_FILE_NOT_FOUND
	if _initial_seed_available:
		last_error = OK
		return
	if last_error != OK:
		return
	if not config.has_section_key("favorites", "instruments"):
		last_error = ERR_INVALID_DATA
		return
	var stored: Variant = config.get_value("favorites", "instruments")
	if not stored is Array:
		last_error = ERR_INVALID_DATA
		return
	for entry: Variant in stored:
		var record := _record(entry) if entry is Dictionary else {}
		if record.is_empty():
			last_error = ERR_INVALID_DATA
		elif not has(record):
			_instruments.append(record)


func _save(updated: Array[Dictionary]) -> Error:
	var config := ConfigFile.new()
	config.set_value("favorites", "instruments", updated)
	var pending := "%s.%d.%d.tmp" % [_path, OS.get_process_id(), Time.get_ticks_usec()]
	last_error = config.save(pending)
	if last_error == OK:
		last_error = DirAccess.rename_absolute(pending, _path)
	if last_error != OK:
		if FileAccess.file_exists(pending):
			DirAccess.remove_absolute(pending)
		return last_error
	_instruments = updated
	_initial_seed_available = false
	changed.emit()
	return OK


static func _record(instrument: Dictionary) -> Dictionary:
	var provider := str(instrument.get("provider", "")).strip_edges().to_lower()
	var symbol := _canonical_symbol(provider, str(instrument.get("symbol", "")))
	if symbol.is_empty():
		return {}
	if provider == "okx":
		return _okx_record(instrument, symbol)
	var market: String = MARKET_BY_PROVIDER.get(provider, "")
	if str(instrument.get("market", market)) != market:
		return {}
	return {"provider": provider, "symbol": symbol, "market": market,
		"name": str(instrument.get("name", symbol))}


static func _okx_record(instrument: Dictionary, symbol: String) -> Dictionary:
	var inst_type := _okx_instrument_type(symbol)
	var default_market := "options" if inst_type == "OPTION" else "crypto"
	var market := str(instrument.get("market", default_market)).strip_edges().to_lower()
	if market not in OKX_MARKETS or (market == "options") != (inst_type == "OPTION"):
		return {}
	var record := {"provider": "okx", "symbol": symbol, "market": market,
		"name": str(instrument.get("name", symbol))}
	if instrument.has("inst_type"):
		if str(instrument.inst_type).strip_edges().to_upper() != inst_type:
			return {}
		record["inst_type"] = inst_type
	for field: String in OKX_TEXT_FIELDS:
		if not instrument.has(field):
			continue
		if not instrument[field] is String:
			return {}
		record[field] = instrument[field]
	var opt_type: String = record.get("opt_type", "")
	if not opt_type.is_empty() and (inst_type != "OPTION" or not symbol.ends_with("-" + opt_type)):
		return {}
	if instrument.has("exp_time"):
		if not instrument.exp_time is int or instrument.exp_time < 0:
			return {}
		record["exp_time"] = instrument.exp_time
	if instrument.has("strike"):
		var strike: Variant = instrument.strike
		if (not strike is float and not strike is int) or not is_finite(float(strike)) or strike < 0:
			return {}
		record["strike"] = strike
	return record


static func _canonical_symbol(provider: String, raw_symbol: String) -> String:
	var symbol := raw_symbol.strip_edges().to_upper()
	match provider:
		"ashare":
			var prefixed := _ashare_prefix.search(symbol)
			if prefixed != null:
				return prefixed.get_string(2) + "." + prefixed.get_string(1)
			return symbol if _ashare_symbol.search(symbol) != null else ""
		"alpaca":
			symbol = symbol.replace("-", ".")
			return symbol if _alpaca_symbol.search(symbol) != null else ""
		"okx":
			symbol = symbol.replace("/", "-")
			if not _okx_instrument_type(symbol).is_empty():
				return symbol
			symbol = symbol.replace("_", "-")
			return symbol if _legacy_okx_symbol.search(symbol) != null else ""
	return ""


static func _okx_instrument_type(symbol: String) -> String:
	var inst_type := OKXFeed.instrument_type(symbol)
	if not inst_type.is_empty():
		return inst_type
	# Keep previously saved favorites with legacy swap quote currencies readable.
	return "SWAP" if _legacy_okx_symbol.search(symbol) != null else ""
