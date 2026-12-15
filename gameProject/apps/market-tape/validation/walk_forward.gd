extends SceneTree

const MarketModel := preload("res://data/market_model.gd")
const HORIZONS := [60, 300, 900]
const BASELINE := "last_price"
const MS_PER_DAY := 86_400_000
const MS_PER_SECOND := 1_000
const MAX_TIMESTAMP := 253_402_300_799_999
const MAX_SUB_MS := 999_999
const DIRECTION_TIE_BPS := 0.001
const INTERVAL_MISSCOVERAGE := 0.20

var _options := {
	"paths": [],
	"methods": ["forecast"],
	"stride_seconds": 120,
	"target_age_seconds": 15,
	"max_gap_seconds": 45,
	"shared_path": false,
	"quotes": "none",
	"summary": "",
	"observations": "",
	"from_day": "",
	"through_day": "",
}
var _observations: FileAccess
var _error := ""


class Scores:
	var count := 0
	var abs_error := 0.0
	var squared_error := 0.0
	var signed_error := 0.0
	var abs_error_bps := 0.0
	var squared_error_bps := 0.0
	var signed_error_bps := 0.0
	var right_direction := 0
	var actual_moves := 0
	var predicted_moves := 0
	var predicted_and_actual_moves := 0
	var interval_count := 0
	var interval_hits := 0
	var interval_width_bps := 0.0
	var interval_score_bps := 0.0

	func add(anchor: float, actual: float, mid: float, interval: Dictionary = {}) -> void:
		var error: float = mid - actual
		var scale: float = 10000.0 / anchor
		var error_bps: float = error * scale
		count += 1
		abs_error += absf(error)
		squared_error += error * error
		signed_error += error
		abs_error_bps += absf(error_bps)
		squared_error_bps += error_bps * error_bps
		signed_error_bps += error_bps

		var actual_move: float = (actual - anchor) * scale
		var predicted_move: float = (mid - anchor) * scale
		var actual_changed: bool = absf(actual_move) > DIRECTION_TIE_BPS
		var predicted_changed: bool = absf(predicted_move) > DIRECTION_TIE_BPS
		actual_moves += int(actual_changed)
		predicted_moves += int(predicted_changed)
		predicted_and_actual_moves += int(predicted_changed and actual_changed)
		right_direction += int(actual_changed and predicted_changed and signf(actual_move) == signf(predicted_move))

		if not interval.is_empty():
			interval_count += 1
			var low: float = interval.low
			var high: float = interval.high
			interval_hits += int(low <= actual and actual <= high)
			var width: float = (high - low) * scale
			interval_width_bps += width
			var miss_distance: float = maxf(low - actual, maxf(actual - high, 0.0)) * scale
			interval_score_bps += width + (2.0 / INTERVAL_MISSCOVERAGE) * miss_distance

	func result() -> Dictionary:
		return {
			"n": count,
			"mae_price": _mean(abs_error, count),
			"rmse_price": sqrt(squared_error / count) if count > 0 else null,
			"bias_price": _mean(signed_error, count),
			"mae_bps": _mean(abs_error_bps, count),
			"rmse_bps": sqrt(squared_error_bps / count) if count > 0 else null,
			"bias_bps": _mean(signed_error_bps, count),
			"actual_moves": actual_moves,
			"predicted_moves": predicted_moves,
			"predicted_and_actual_moves": predicted_and_actual_moves,
			"direction_hits": right_direction,
			"direction_accuracy_on_actual_moves": _mean(right_direction, actual_moves),
			"direction_accuracy_when_both_move": _mean(right_direction, predicted_and_actual_moves),
			"interval_n": interval_count,
			"interval_coverage": _mean(interval_hits, interval_count),
			"interval_width_mean_bps": _mean(interval_width_bps, interval_count),
			"interval_score_80_bps": _mean(interval_score_bps, interval_count),
		}

	func _mean(total: float, denominator: int) -> Variant:
		return total / denominator if denominator > 0 else null


func _initialize() -> void:
	quit(_run())


func _run() -> int:
	if not _parse_args(OS.get_cmdline_user_args()):
		if not _error.is_empty():
			printerr(_error)
			return 2
		return 0
	var model := MarketModel.new()
	for method: String in _options.methods:
		if not model.has_method(method):
			printerr("Production model has no forecast method: " + method)
			return 2

	if not _options.observations.is_empty():
		_observations = FileAccess.open(_options.observations, FileAccess.WRITE)
		if _observations == null:
			printerr("Cannot open observations CSV for writing: " + str(_options.observations))
			return 2
		var headers := PackedStringArray(["input", "day", "segment", "horizon_seconds", "observation_ts",
			"anchor_ts", "anchor_price", "target_ts", "actual_ts", "actual_price", "matched"])
		for method: String in _options.methods:
			headers.append_array(PackedStringArray([method + "_mid", method + "_low", method + "_high"]))
		_observations.store_csv_line(headers)

	var aggregate: Dictionary = _new_group()
	var files: Array[Dictionary] = []
	for path: String in _options.paths:
		var trades: Array[Dictionary] = _read_trades(path)
		if not _error.is_empty():
			printerr(_error)
			return 2
		var quote_path: String = path.get_basename() + "_quotes.csv"
		var include_quotes: bool = _options.quotes == "required" \
			or (_options.quotes == "optional" and FileAccess.file_exists(quote_path))
		var quotes: Array[Dictionary] = []
		if include_quotes:
			quotes = _read_quotes(quote_path)
		if not _error.is_empty():
			printerr(_error)
			return 2
		var info: Dictionary = _walk_file(path, trades, quotes, model, aggregate)
		if include_quotes:
			info["quote_source"] = {"path": quote_path, "sha256": FileAccess.get_sha256(quote_path), "quotes": quotes.size()}
		if not _error.is_empty():
			printerr(_error)
			return 2
		files.append(info)
		printerr("%s  %d trades, %d evaluated days" % [path.get_file(), trades.size(), info.days.size()])

	if _observations != null:
		_observations.close()
	if _count_targets(aggregate) == 0:
		printerr("No eligible target trades for the requested walk-forward run.")
		return 1
	var report := {
		"method": {
			"target": "Last trade at or before each forecast endpoint, after observation time",
			"baseline": "Latest observed trade price carried forward",
			"model_input": "Only trades and optional quote events at or before the observation time",
			"matching": "matched contains exactly the same targets for all selected methods and baseline",
			"bps_scale": "10,000 / latest observed trade price",
			"direction_tie_bps": DIRECTION_TIE_BPS,
			"interval_score_central_nominal": 1.0 - INTERVAL_MISSCOVERAGE,
			"methods": _options.methods,
			"horizons_seconds": HORIZONS,
			"stride_seconds": _options.stride_seconds,
			"target_age_seconds": _options.target_age_seconds,
			"max_gap_seconds": _options.max_gap_seconds,
			"shared_path": _options.shared_path,
			"quote_sidecars": _options.quotes,
			"from_day_utc": _options.from_day,
			"through_day_utc": _options.through_day,
		},
		"aggregate": _result_group(aggregate),
		"files": files,
	}
	var serialized := JSON.stringify(report, "\t")
	if _options.summary.is_empty():
		print(serialized)
	else:
		var output := FileAccess.open(_options.summary, FileAccess.WRITE)
		if output == null:
			printerr("Cannot open summary JSON for writing: " + str(_options.summary))
			return 2
		output.store_line(serialized)
		output.close()
		print("Wrote " + str(_options.summary))
	return 0


func _parse_args(args: PackedStringArray) -> bool:
	if args.is_empty() or "--help" in args:
		print("godot --headless --path market-tape --script res://validation/walk_forward.gd -- --input=/path/tape.csv")
		print("Repeat --input for separate instruments. Options:")
		print("  --methods=forecast [--summary=/tmp/results.json] [--observations=/tmp/observations.csv]")
		print("  --stride-seconds=120 [--target-age-seconds=15] [--max-gap-seconds=45]")
		print("  --from-day=YYYY-MM-DD [--through-day=YYYY-MM-DD]")
		print("  --shared-path=true reuses a 900s path when each method's shorter predictions are its prefixes")
		print("  --quotes=none|optional|required reads normalized quote sidecars named <input>_quotes.csv")
		return false
	var used := {}
	for arg: String in args:
		var pieces := arg.trim_prefix("--").split("=", true, 1)
		if not arg.begins_with("--") or pieces.size() != 2 or pieces[1].is_empty():
			_error = "Expected --option=value: " + arg
			return false
		var key: String = pieces[0]
		var value: String = pieces[1]
		if key != "input" and used.has(key):
			_error = "Duplicate option: --" + key
			return false
		used[key] = true
		match key:
			"input":
				if value in _options.paths:
					_error = "Input supplied twice: " + value
					return false
				_options.paths.append(value)
			"summary", "observations":
				_options[key] = value
			"methods":
				var methods := value.split(",", false)
				if methods.is_empty():
					_error = "Provide one or more production forecast method names"
					return false
				var unique := {}
				for method: String in methods:
					if not method.begins_with("forecast") or unique.has(method):
						_error = "Invalid or duplicate forecast method: " + method
						return false
					unique[method] = true
				_options.methods = methods
			"stride-seconds", "target-age-seconds", "max-gap-seconds":
				var seconds := value.to_int()
				if not value.is_valid_int() or seconds < 1 or seconds > 3_600:
					_error = "Expected an integer in [1, 3600] for --" + key
					return false
				_options[key.replace("-", "_")] = seconds
			"from-day", "through-day":
				if not _is_day(value):
					_error = "Expected a UTC date in YYYY-MM-DD form for --" + key
					return false
				_options[key.replace("-", "_")] = value
			"shared-path":
				if value not in ["true", "false"]:
					_error = "Expected true or false for --shared-path"
					return false
				_options.shared_path = value == "true"
			"quotes":
				if value not in ["none", "optional", "required"]:
					_error = "Expected none, optional, or required for --quotes"
					return false
				_options.quotes = value
			_:
				_error = "Unknown option: --" + key
				return false
	if _options.paths.is_empty():
		_error = "Provide at least one --input CSV"
	elif not _options.from_day.is_empty() and not _options.through_day.is_empty() and _options.from_day > _options.through_day:
		_error = "--from-day must be on or before --through-day"
	elif not _options.observations.is_empty() and _options.observations == _options.summary:
		_error = "Summary and observations need distinct paths"
	for path: String in _options.paths:
		if path == _options.observations or path == _options.summary:
			_error = "Output paths must differ from the input paths"
		var quote_path: String = path.get_basename() + "_quotes.csv"
		if _options.quotes != "none" and (quote_path == _options.observations or quote_path == _options.summary):
			_error = "Output paths must differ from the quote sidecars"
	return _error.is_empty()


func _read_trades(path: String) -> Array[Dictionary]:
	var trades: Array[Dictionary] = []
	var file := FileAccess.open(path, FileAccess.READ)
	if file == null:
		_error = "Cannot read " + path
		return trades
	var header := file.get_csv_line()
	var columns: Dictionary = _map_header(header, ["ts", "price", "size", "side", "id"], path)
	if columns.is_empty():
		return trades
	var side_codes := {"1": 1, "+1": 1, "-1": -1, "0": 0, "buy": 1, "sell": -1, "unknown": 0}
	var ids := {}
	var width: int = header.size()
	var ts_col: int = columns.ts
	var price_col: int = columns.price
	var size_col: int = columns.size
	var side_col: int = columns.side
	var id_col: int = columns.id
	var sub_col: int = columns.get("sub_ms", -1)
	var reordered := false
	var row := 1
	while file.get_position() < file.get_length():
		row += 1
		var values := file.get_csv_line()
		if values.size() == 1 and values[0].strip_edges().is_empty():
			continue
		if values.size() != width:
			_error = "Unexpected CSV width in %s at row %d" % [path, row]
			return []
		var ts_text: String = values[ts_col].strip_edges()
		var price_text: String = values[price_col].strip_edges()
		var size_text: String = values[size_col].strip_edges()
		var side_text: String = values[side_col].strip_edges().to_lower()
		var sub_text: String = "0" if sub_col < 0 else values[sub_col].strip_edges()
		var id: String = values[id_col].strip_edges()
		var ts: int = ts_text.to_int()
		var sub: int = sub_text.to_int()
		var price: float = price_text.to_float()
		var size: float = size_text.to_float()
		if not ts_text.is_valid_int() or not sub_text.is_valid_int() or not price_text.is_valid_float() or not size_text.is_valid_float() \
				or ts < 1 or ts > MAX_TIMESTAMP or sub < 0 or sub > MAX_SUB_MS or price <= 0.0 or size <= 0.0 \
				or not is_finite(price * size) or not side_codes.has(side_text) or id.is_empty():
			_error = "Invalid normalized trade in %s at row %d" % [path, row]
			return []
		var trade := {"ts": ts, "sub_ms": sub, "price": price, "size": size, "side": side_codes[side_text], "id": id}
		if ids.has(id):
			if trades[ids[id]] == trade:
				continue
			_error = "Conflicting trade ID in %s at row %d" % [path, row]
			return []
		if not trades.is_empty():
			var previous: Dictionary = trades.back()
			reordered = reordered or ts < previous.ts or (ts == previous.ts and sub < previous.sub_ms)
		ids[id] = trades.size()
		trades.append(trade)
	file.close()
	if trades.is_empty():
		_error = "No trade rows in " + path
	elif reordered:
		trades.sort_custom(func(a: Dictionary, b: Dictionary) -> bool:
			if a.ts != b.ts:
				return a.ts < b.ts
			if a.sub_ms != b.sub_ms:
				return a.sub_ms < b.sub_ms
			return ids[a.id] < ids[b.id])
	return trades


func _read_quotes(path: String) -> Array[Dictionary]:
	var quotes: Array[Dictionary] = []
	var file := FileAccess.open(path, FileAccess.READ)
	if file == null:
		_error = "Cannot read quote sidecar " + path
		return quotes
	var header := file.get_csv_line()
	var columns: Dictionary = _map_header(header, ["ts", "bid", "ask", "bid_size", "ask_size"], path)
	if columns.is_empty():
		return quotes
	var width: int = header.size()
	var ts_col: int = columns.ts
	var sub_col: int = columns.get("sub_ms", -1)
	var value_columns := [columns.bid, columns.ask, columns.bid_size, columns.ask_size]
	var row := 1
	while file.get_position() < file.get_length():
		row += 1
		var values := file.get_csv_line()
		if values.size() == 1 and values[0].strip_edges().is_empty():
			continue
		if values.size() != width:
			_error = "Unexpected quote CSV width in %s at row %d" % [path, row]
			return []
		var ts_text: String = values[ts_col].strip_edges()
		var sub_text: String = "0" if sub_col < 0 else values[sub_col].strip_edges()
		var ts: int = ts_text.to_int()
		var sub: int = sub_text.to_int()
		if not ts_text.is_valid_int() or not sub_text.is_valid_int() or ts < 1 or ts > MAX_TIMESTAMP or sub < 0 or sub > MAX_SUB_MS:
			_error = "Invalid timestamp in %s at row %d" % [path, row]
			return []
		var fields := PackedFloat64Array()
		for column: int in value_columns:
			var field: String = values[column].strip_edges()
			var amount: float = field.to_float()
			if not field.is_valid_float() or not is_finite(amount) or amount < 0.0:
				_error = "Invalid quote value in %s at row %d" % [path, row]
				return []
			fields.append(amount)
		if not quotes.is_empty():
			var previous: Dictionary = quotes.back()
			if ts < previous.ts or (ts == previous.ts and sub < previous.sub_ms):
				_error = "Quote timestamps must be ordered in %s at row %d" % [path, row]
				return []
		quotes.append({"ts": ts, "sub_ms": sub, "bid": fields[0], "ask": fields[1],
			"bid_size": fields[2], "ask_size": fields[3]})
	file.close()
	return quotes


func _map_header(header: PackedStringArray, required: Array, path: String) -> Dictionary:
	var columns := {}
	for index: int in header.size():
		var key: String = header[index].trim_prefix("\ufeff").strip_edges().to_lower()
		if key.is_empty() or columns.has(key):
			_error = "Empty or duplicate CSV header in " + path
			return {}
		columns[key] = index
	for key: String in required:
		if not columns.has(key):
			_error = "Missing field '%s' in %s" % [key, path]
			return {}
	return columns


func _walk_file(path: String, trades: Array[Dictionary], quotes: Array[Dictionary],
		model: RefCounted, aggregate: Dictionary) -> Dictionary:
	var file_group: Dictionary = _new_group()
	var day_groups := {}
	var day_details := {}
	var first := 0
	var day_name: String = _utc_day(trades.front().ts)
	var max_gap_ms: int = _options.max_gap_seconds * MS_PER_SECOND
	for past: int in range(1, trades.size() + 1):
		var next_day := ""
		if past < trades.size():
			var ts: int = trades[past].ts
			var previous_ts: int = trades[past - 1].ts
			next_day = day_name
			@warning_ignore("integer_division")
			if ts / MS_PER_DAY != previous_ts / MS_PER_DAY:
				next_day = _utc_day(ts)
			if next_day == day_name and ts - previous_ts <= max_gap_ms:
				continue
		if _is_selected_day(day_name):
			if not day_groups.has(day_name):
				day_groups[day_name] = _new_group()
				day_details[day_name] = {"trades": 0, "segments": 0, "start_ts": trades[first].ts, "end_ts": 0}
			var day: Dictionary = day_details[day_name]
			day.trades += past - first
			day.segments += 1
			day.end_ts = trades[past - 1].ts
			_walk_segment(path, day_name, day.segments, trades, quotes, first, past,
				model, [aggregate, file_group, day_groups[day_name]])
			if not _error.is_empty():
				return {}
		first = past
		day_name = next_day
	for day: String in day_details:
		day_details[day]["metrics"] = _result_group(day_groups[day])
	return {
		"path": path,
		"sha256": FileAccess.get_sha256(path),
		"total_trades": trades.size(),
		"start_ts": trades.front().ts,
		"end_ts": trades.back().ts,
		"days": day_details,
		"metrics": _result_group(file_group),
	}


func _walk_segment(path: String, day: String, segment: int, trades: Array[Dictionary], quotes: Array[Dictionary],
		first: int, past: int, model: RefCounted, groups: Array) -> void:
	model.clear()
	var stride_ms: int = _options.stride_seconds * MS_PER_SECOND
	var freshness_ms: int = _options.target_age_seconds * MS_PER_SECOND
	var first_ts: int = trades[first].ts
	var last_ts: int = trades[past - 1].ts
	@warning_ignore("integer_division")
	var origin: int = ((first_ts + stride_ms - 1) / stride_ms) * stride_ms
	var cursor := first
	@warning_ignore("integer_division")
	var earliest_quote: int = maxi((first_ts / MS_PER_DAY) * MS_PER_DAY, first_ts - MarketModel.QUOTE_MAX_AGE_MS)
	var quote_cursor := _as_of(quotes, 0, quotes.size(), earliest_quote - 1) + 1
	while origin <= last_ts:
		while cursor < past and _arrived(trades[cursor], origin):
			if not model.add_trade(trades[cursor]):
				_error = "Normalized trade was rejected by the production model in " + path
				return
			cursor += 1
		while quote_cursor < quotes.size() and _arrived(quotes[quote_cursor], origin):
			if not model.add_quote(quotes[quote_cursor]):
				_error = "Normalized quote was rejected by the production model in " + path
				return
			quote_cursor += 1
		if cursor == first or origin - int(trades[cursor - 1].ts) > freshness_ms:
			origin += stride_ms
			continue
		var anchor: Dictionary = trades[cursor - 1]
		var targets := {}
		for horizon: int in HORIZONS:
			var target: int = int(anchor.ts) + horizon * MS_PER_SECOND
			if target > last_ts:
				continue
			var actual_index := _as_of(trades, cursor, past, target)
			if actual_index < cursor or target - int(trades[actual_index].ts) > freshness_ms:
				continue
			targets[horizon] = trades[actual_index]
		var forecasts_by_horizon: Dictionary = _forecast_ends(model, anchor, targets)
		if not _error.is_empty():
			return
		for horizon: int in targets:
			var forecasts: Dictionary = forecasts_by_horizon[horizon]
			var actual: Dictionary = targets[horizon]
			var matched: bool = forecasts.size() == _options.methods.size()
			for group: Dictionary in groups:
				_record_scores(group[horizon], anchor.price, actual.price, forecasts, matched)
			if _observations != null:
				_write_observation(path, day, segment, horizon, origin, anchor,
					int(anchor.ts) + horizon * MS_PER_SECOND, actual, forecasts, matched)
		origin += stride_ms


func _forecast_ends(model: RefCounted, anchor: Dictionary, targets: Dictionary) -> Dictionary:
	var forecasts := {}
	if targets.is_empty():
		return forecasts
	for horizon: int in targets:
		forecasts[horizon] = {}
	for method: String in _options.methods:
		if _options.shared_path:
			var longest: int = targets.keys().max()
			@warning_ignore("integer_division")
			var path_steps: int = longest / HORIZONS.front()
			var shared: Dictionary = model.call(method, longest, path_steps, anchor.ts)
			var path_points: Array = shared.get("points", [])
			for horizon: int in targets:
				@warning_ignore("integer_division")
				var index: int = horizon / HORIZONS.front()
				_record_endpoint(forecasts[horizon], method, path_points, index, horizon, anchor)
		else:
			for horizon: int in targets:
				var forecast: Dictionary = model.call(method, horizon, 1, anchor.ts)
				_record_endpoint(forecasts[horizon], method, forecast.get("points", []), 1, horizon, anchor)
	return forecasts


func _record_endpoint(bucket: Dictionary, method: String, points: Array, index: int, horizon: int, anchor: Dictionary) -> void:
	if points.is_empty():
		return
	if points.size() <= index:
		_error = "Forecast %s returned too few points at %d" % [method, anchor.ts]
		return
	var start: Dictionary = points.front()
	var end: Dictionary = points[index]
	var target: int = int(anchor.ts) + horizon * MS_PER_SECOND
	if start.ts != anchor.ts or start.mid != anchor.price or end.ts != target \
			or not is_finite(end.mid) or not is_finite(end.low) or not is_finite(end.high) \
			or end.low <= 0.0 or end.low > end.mid or end.mid > end.high:
		_error = "Invalid forecast timestamps or prices in %s at %d" % [method, anchor.ts]
		return
	bucket[method] = end


func _record_scores(bucket: Dictionary, anchor: float, actual: float, forecasts: Dictionary, matched: bool) -> void:
	bucket.available[BASELINE].add(anchor, actual, anchor)
	for method: String in forecasts:
		var point: Dictionary = forecasts[method]
		bucket.available[method].add(anchor, actual, point.mid, point)
		bucket.paired_baseline[method].add(anchor, actual, anchor)
	if matched:
		bucket.matched[BASELINE].add(anchor, actual, anchor)
		for method: String in forecasts:
			var point: Dictionary = forecasts[method]
			bucket.matched[method].add(anchor, actual, point.mid, point)


func _write_observation(path: String, day: String, segment: int, horizon: int, origin: int, anchor: Dictionary,
		target: int, actual: Dictionary, forecasts: Dictionary, matched: bool) -> void:
	var row := PackedStringArray([path, day, str(segment), str(horizon), str(origin), str(anchor.ts), str(anchor.price),
		str(target), str(actual.ts), str(actual.price), str(int(matched))])
	for method: String in _options.methods:
		var point: Dictionary = forecasts.get(method, {})
		row.append_array(PackedStringArray([str(point.get("mid", "")), str(point.get("low", "")), str(point.get("high", ""))]))
	_observations.store_csv_line(row)


func _new_group() -> Dictionary:
	var group := {}
	for horizon: int in HORIZONS:
		var matched := {BASELINE: Scores.new()}
		var available := {BASELINE: Scores.new()}
		var paired_baseline := {}
		for method: String in _options.methods:
			matched[method] = Scores.new()
			available[method] = Scores.new()
			paired_baseline[method] = Scores.new()
		group[horizon] = {"matched": matched, "available": available, "paired_baseline": paired_baseline}
	return group


func _result_group(group: Dictionary) -> Dictionary:
	var result := {}
	for horizon: int in HORIZONS:
		var bucket := {}
		for kind: String in group[horizon]:
			bucket[kind] = {}
			for method: String in group[horizon][kind]:
				bucket[kind][method] = group[horizon][kind][method].result()
		result[str(horizon)] = bucket
	return result


func _count_targets(group: Dictionary) -> int:
	var count := 0
	for horizon: int in HORIZONS:
		count += group[horizon].available[BASELINE].count
	return count


func _as_of(trades: Array[Dictionary], first: int, past: int, ts: int) -> int:
	while first < past:
		@warning_ignore("integer_division")
		var middle := first + (past - first) / 2
		if _arrived(trades[middle], ts):
			first = middle + 1
		else:
			past = middle
	return first - 1


func _arrived(trade: Dictionary, ts: int) -> bool:
	return trade.ts < ts or (trade.ts == ts and trade.sub_ms == 0)


func _utc_day(ts: int) -> String:
	@warning_ignore("integer_division")
	return Time.get_date_string_from_unix_time(ts / MS_PER_SECOND)


func _is_day(value: String) -> bool:
	if value.length() != 10 or value[4] != "-" or value[7] != "-":
		return false
	if not (value.left(4) + value.substr(5, 2) + value.right(2)).is_valid_int():
		return false
	var stamp: int = Time.get_unix_time_from_datetime_string(value + "T00:00:00")
	return Time.get_date_string_from_unix_time(stamp) == value


func _is_selected_day(day: String) -> bool:
	return (_options.from_day.is_empty() or _options.from_day <= day) and (_options.through_day.is_empty() or day <= _options.through_day)
