extends Control

signal view_changed

const TrendAnalysis := preload("res://data/trend_analysis.gd")
const BUY := Color("#36d8af")
const SELL := Color("#ff896f")
const UNKNOWN := Color("#919eaf")
const FORECAST := Color("#9dafff")
const FORECAST_UP := Color("#ff7884")
const FORECAST_DOWN := Color("#78acff")
const INK := Color("#e5eef5")
const SECONDARY := Color("#a5b5c4")
const MUTED := Color("#7990a3")
const GRID := Color("#20313e")
const MOBILE_HISTORY := Color("#0d1822")
const MOBILE_FORECAST := Color("#151c32")
const MOBILE_PROFILE := Color("#11212b")
const MOBILE_GUIDE := Color("#2b4053")
const MOBILE_AXIS := Color("#a2b5c6")
const MOBILE_LAST := Color("#8beddd")
const MS_MINUTE := 60_000
const MAX_PLOT_COLUMNS := 225
const COMPACT_VIEWPORT_HEIGHT := 740.0
const NARROW_CHART_WIDTH := 760.0

class PointerLayer extends Control:
	var chart: Control

	func _draw() -> void:
		chart.paint_pointer(self)

var model: RefCounted
var typeface: Font
var mono: Font
var forecast_seconds := 300
var forecast_instrument := ""
var amount_unit := "股"
var price_unit := ""
var interval_applies_to_market := false
var simulated_tape := false
var mobile_presentation := false
var allow_forecast := true
var unavailable_message := ""
var following := true
var interval_ms := 30 * MS_MINUTE
var frame: Dictionary = {}
var scenario: Dictionary = {}
var observed_trend: Dictionary = {}
var latest_trade_snapshot: Dictionary = {}

var _right_ts := 0
var _start_ts := 0
var _end_ts := 0
var _span_ms := 0
var _lo := 0.0
var _hi := 1.0
var _plot := Rect2()
var _now_x := 0.0
var _forecast_x := 0.0
var _profile_left := 0.0
var _pointer := Vector2(-1, -1)
var _pointer_layer: PointerLayer
var _cells_at: Dictionary = {}
var _profiles_at: Dictionary = {}
var _phone_trace_segments: Array[PackedVector2Array] = []
var _drag_origin := Vector2.ZERO
var _drag_right_ts := 0
var _drag_width := 0.0
var _drag_updated_at := 0
var _drag_active := false
var _drag_changed := false
var _compact_layout := false
var _narrow_layout := false
var _touches: Dictionary = {}
var _touch_pinched := false
var _pinch_distance := 0.0


func _ready() -> void:
	_adapt_viewport()
	get_viewport().size_changed.connect(_adapt_viewport)
	size_flags_vertical = Control.SIZE_EXPAND_FILL
	mouse_filter = Control.MOUSE_FILTER_STOP
	mouse_default_cursor_shape = Control.CURSOR_CROSS
	_pointer_layer = PointerLayer.new()
	_pointer_layer.chart = self
	_pointer_layer.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_pointer_layer.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	add_child(_pointer_layer)
	mouse_exited.connect(_on_mouse_exited)
	resized.connect(refresh)


func _adapt_viewport() -> void:
	_compact_layout = get_viewport_rect().size.y < COMPACT_VIEWPORT_HEIGHT
	custom_minimum_size.y = 480.0 if mobile_presentation else (164.0 if _compact_layout else 276.0)


func set_interval(value: int) -> void:
	interval_ms = value
	follow_latest()


func follow_latest() -> void:
	following = true
	_right_ts = 0
	refresh()


func refresh() -> void:
	if model == null:
		return
	var bounds: Dictionary = model.bounds()
	latest_trade_snapshot = model.latest_trade().duplicate()
	var earliest: int = bounds.start_ts
	var latest: int = bounds.end_ts
	_narrow_layout = size.x <= NARROW_CHART_WIDTH
	var top := 46.0 if _narrow_layout else (42.0 if _compact_layout else 49.0)
	var bottom := 70.0 if _narrow_layout else (54.0 if _compact_layout else 63.0)
	var left := clampf(size.x * 0.112, 56.0, 76.0) if _narrow_layout else 78.0
	var right_pad := 12.0 if _narrow_layout else 22.0
	if mobile_presentation:
		top = 53.0
		bottom = 66.0
		left = clampf(size.x * 0.135, 68.0, 92.0)
		right_pad = 18.0
	_plot = Rect2(left, top, maxf(1.0, size.x - left - right_pad), maxf(1.0, size.y - top - bottom))
	var profile_width := minf(_plot.size.x * 0.29, clampf(_plot.size.x * 0.17, 76.0, 112.0)) \
		if _narrow_layout else clampf(_plot.size.x * 0.15, 114.0, 189.0)
	if mobile_presentation:
		profile_width = minf(_plot.size.x * 0.28, clampf(_plot.size.x * 0.18, 86.0, 116.0))
	_profile_left = _plot.end.x - profile_width
	_forecast_x = maxf(_plot.position.x, _profile_left - (8.0 if _narrow_layout or mobile_presentation else 14.0))
	var right: int = latest if following else clampi(_right_ts, earliest, latest)
	var span: int = interval_ms if interval_ms > 0 else maxi(1_000, right - earliest)
	_span_ms = span
	_end_ts = right
	_start_ts = maxi(0, right - span)
	_now_x = _forecast_x
	if following:
		var ratio: float = float(forecast_seconds * 1000) / (span + forecast_seconds * 1000)
		var width: float = _forecast_x - _plot.position.x
		var forecast_share := 0.265 if mobile_presentation else (0.24 if _narrow_layout else 0.21)
		_now_x -= clampf(ratio, forecast_share, 0.41) * width
	frame = {}
	scenario = {}
	observed_trend = {}
	_cells_at.clear()
	_profiles_at.clear()
	_phone_trace_segments.clear()
	if latest > 0:
		var columns: int = clampi(roundi((_now_x - _plot.position.x) / (7.0 if mobile_presentation else 4.8)),
			20, MAX_PLOT_COLUMNS)
		var rows: int = clampi(roundi(_plot.size.y / (12.0 if mobile_presentation else 9.0)),
			12 if _compact_layout or mobile_presentation else 22, 64)
		frame = model.frame(_start_ts, _end_ts, columns, rows)
		if not frame.is_empty() and int(frame.get("count", 0)) > 0:
			observed_trend = TrendAnalysis.analyze(model.trades, _end_ts)
			_lo = float(frame.min_price)
			_hi = float(frame.max_price)
			if following and allow_forecast:
				scenario = model.forecast(forecast_seconds, 24, latest, forecast_instrument)
			for point: Dictionary in scenario.get("points", []):
				_lo = minf(_lo, point.low)
				_hi = maxf(_hi, point.high)
			var air: float = maxf((_hi - _lo) * 0.062, 0.000001)
			_lo = maxf(0.0, _lo - air)
			_hi += air
			for cell: Dictionary in frame.cells:
				_cells_at[Vector2i(cell.column, cell.row)] = cell
			for row: Dictionary in frame.profile:
				_profiles_at[int(row.row)] = row
			if mobile_presentation:
				_cache_phone_trade_path()
	queue_redraw()
	if _pointer_layer != null:
		_pointer_layer.queue_redraw()
	view_changed.emit()


func _gui_input(event: InputEvent) -> void:
	if model == null:
		return
	if event is InputEventScreenTouch and event.device != InputEvent.DEVICE_ID_EMULATION:
		_on_touch(event)
		return
	if event is InputEventScreenDrag and event.device != InputEvent.DEVICE_ID_EMULATION:
		_on_touch_drag(event)
		return
	if event.device == InputEvent.DEVICE_ID_EMULATION or not _touches.is_empty():
		return
	if event is InputEventMouseMotion:
		_pointer = event.position
		if _drag_active:
			var now: int = Time.get_ticks_msec()
			if now - _drag_updated_at >= 32:
				_pan(event.position)
				_drag_updated_at = now
		_pointer_layer.queue_redraw()
	elif event is InputEventMouseButton:
		if event.button_index == MOUSE_BUTTON_LEFT:
			if event.pressed and _in_history(event.position):
				_begin_pan(event.position)
			elif not event.pressed:
				if _drag_active:
					_pan(event.position)
				_drag_active = false
				_pointer_layer.queue_redraw()
		if event.pressed and _in_history(event.position):
			if event.button_index == MOUSE_BUTTON_WHEEL_UP:
				_zoom(0.75, event.position.x)
				accept_event()
			elif event.button_index == MOUSE_BUTTON_WHEEL_DOWN:
				_zoom(1.33, event.position.x)
				accept_event()


func _begin_pan(position: Vector2) -> void:
	_drag_active = true
	_drag_changed = false
	_drag_origin = position
	_drag_right_ts = _end_ts
	_drag_width = maxf(1, _now_x - _plot.position.x)
	_drag_updated_at = 0


func _on_touch(event: InputEventScreenTouch) -> void:
	if event.pressed:
		if not _plot.has_point(event.position) or _touches.size() >= 2:
			return
		if _touches.is_empty():
			_touch_pinched = false
			_drag_active = false
			_drag_changed = false
			if _in_history(event.position):
				_begin_pan(event.position)
		elif not _drag_active or not _in_history(event.position):
			return
		_touches[event.index] = event.position
		if _touches.size() == 2:
			var fingers: Array = _touches.values()
			_pinch_distance = fingers[0].distance_to(fingers[1])
			_touch_pinched = true
			_drag_active = false
			_pointer = Vector2(-1, -1)
	elif _touches.has(event.index):
		_touches.erase(event.index)
		if _touches.is_empty():
			if _drag_active and not event.canceled:
				_pan(event.position)
			_pointer = event.position if not _drag_changed and not _touch_pinched and not event.canceled \
				else Vector2(-1, -1)
			_drag_active = false
			_pinch_distance = 0.0
	else:
		return
	_pointer_layer.queue_redraw()
	accept_event()


func _on_touch_drag(event: InputEventScreenDrag) -> void:
	if not _touches.has(event.index):
		return
	_touches[event.index] = event.position
	var now := Time.get_ticks_msec()
	if _touches.size() == 2:
		var fingers: Array = _touches.values()
		var distance: float = fingers[0].distance_to(fingers[1])
		if distance >= 8.0 and now - _drag_updated_at >= 32:
			if _pinch_distance >= 8.0 and absf(distance - _pinch_distance) >= 2.0:
				var center: Vector2 = (fingers[0] + fingers[1]) * 0.5
				_zoom(_pinch_distance / distance, center.x)
				_drag_updated_at = now
				_pinch_distance = distance
			elif _pinch_distance < 8.0:
				_pinch_distance = distance
	elif _drag_active and now - _drag_updated_at >= 32:
		_pan(event.position)
		_drag_updated_at = now
	accept_event()


func _on_mouse_exited() -> void:
	if not _touches.is_empty():
		return
	_pointer = Vector2(-1, -1)
	_drag_active = false
	_pointer_layer.queue_redraw()


func _in_history(point: Vector2) -> bool:
	return _end_ts > 0 and _plot.has_point(point) and point.x < _now_x


func _pan(position: Vector2) -> void:
	var dx: float = position.x - _drag_origin.x
	if absf(dx) < 4.0 and not _drag_changed:
		return
	var bounds: Dictionary = model.bounds()
	if not _drag_changed:
		following = false
		interval_ms = _span_ms
	_drag_changed = true
	var new_right: int = clampi(_drag_right_ts - roundi(dx * _span_ms / _drag_width), bounds.start_ts, bounds.end_ts)
	if new_right != _right_ts:
		_right_ts = new_right
		refresh()


func _zoom(factor: float, cursor_x: float) -> void:
	var bounds: Dictionary = model.bounds()
	var at: float = clampf(inverse_lerp(_plot.position.x, _now_x, cursor_x), 0.0, 1.0)
	var under_cursor: int = _start_ts + roundi(at * _span_ms)
	var new_span: int = clampi(roundi(_span_ms * factor), 10_000, maxi(7_200_000, bounds.end_ts - bounds.start_ts))
	interval_ms = new_span
	if not following:
		_right_ts = clampi(under_cursor + roundi((1.0 - at) * new_span), bounds.start_ts, bounds.end_ts)
	refresh()


func _draw() -> void:
	if typeface == null or _plot.size.x <= 1 or _plot.size.y <= 1:
		return
	if mobile_presentation:
		_phone_panel()
	else:
		_panel_and_grid()
	if frame.is_empty() or int(frame.get("count", 0)) == 0:
		var message := "等待逐笔成交" if _end_ts == 0 else "此时间窗口无成交"
		var focus := Vector2((_plot.position.x + _now_x) * 0.5, _plot.get_center().y) \
			if mobile_presentation else _plot.get_center()
		_center_text(self, typeface, focus, message, 22 if mobile_presentation else 17, SECONDARY)
		return
	_history_cells()
	if mobile_presentation:
		for points: PackedVector2Array in _phone_trace_segments:
			draw_polyline(points, Color("#7edada", 0.82), 2.25, true)
	_observed_segment()
	_profile()
	if following:
		_projection()
		_latest_marker()


func _observed_segment() -> void:
	var direction: String = observed_trend.get("direction", "")
	if direction not in ["up", "down"]:
		return
	var first: int = observed_trend.start_price_ts
	var last: int = observed_trend.end_price_ts
	if first < _start_ts or last > _end_ts or first >= last:
		return
	var start := Vector2(_x(first), _y(observed_trend.start_price))
	var finish := Vector2(_x(last), _y(observed_trend.end_price))
	if finish.x - start.x < 9.0:
		return
	var tone: Color = BUY if direction == "up" else SELL
	draw_dashed_line(start, finish, Color(tone, 0.66), 1.2, 6.0)
	draw_circle(start, 2.8, tone, true, -1.0, true)
	draw_circle(finish, 2.8, tone, true, -1.0, true)


func _panel_and_grid() -> void:
	var split: Color = Color("#2b4054")
	draw_rect(_plot, Color("#0e1821"))
	if following:
		draw_rect(Rect2(_now_x, _plot.position.y, _profile_left - _now_x, _plot.size.y), Color("#141e32"))
	draw_rect(Rect2(_profile_left, _plot.position.y, _plot.end.x - _profile_left, _plot.size.y), Color("#111d26"))
	if _narrow_layout:
		_text(self, typeface, Vector2(_plot.position.x, 31), "历史成交", 16, SECONDARY)
		_right_text(self, typeface, Vector2(_plot.end.x - 2, 31),
			_fit_text(typeface, "筹码 · 动能", 14, _plot.end.x - _profile_left - 4.0), 14, SECONDARY)
		if following:
			var forecast_label := "未来 %d 分钟" % (forecast_seconds / 60.0)
			_center_text(self, typeface, Vector2((_now_x + _forecast_x) * 0.5, 26),
				_fit_text(typeface, forecast_label, 15, _forecast_x - _now_x - 4.0), 15, FORECAST)
	else:
		_text(self, typeface, Vector2(_plot.position.x, 31), "历史成交" if not following else "历史 / 当前成交", 14, SECONDARY)
		_right_text(self, typeface, Vector2(_plot.end.x, 31), "筹码估计 · 动能", 14, SECONDARY)
		if following:
			_text(self, typeface, Vector2(_now_x + 10, 31), "未来情景", 14, FORECAST)
			_right_text(self, mono, Vector2(_forecast_x, 31), "+%dm" % (forecast_seconds / 60.0), 12, FORECAST)
	if _end_ts > 0 and int(frame.get("count", 0)) > 0:
		_axes()
	draw_rect(_plot, GRID, false, 1.0)
	draw_line(Vector2(_profile_left, _plot.position.y), Vector2(_profile_left, _plot.end.y), split)
	if following:
		draw_line(Vector2(_now_x, _plot.position.y), Vector2(_now_x, _plot.end.y), Color("#6879bc"), 1.0, true)


func _phone_panel() -> void:
	var left := _plot.position.x
	var top := _plot.position.y
	var right := _plot.end.x
	var bottom := _plot.end.y
	draw_rect(_plot, MOBILE_HISTORY)
	if following:
		draw_rect(Rect2(_now_x, top, _profile_left - _now_x, _plot.size.y), MOBILE_FORECAST)
	draw_rect(Rect2(_profile_left, top, right - _profile_left, _plot.size.y), MOBILE_PROFILE)
	var has_trades := int(frame.get("count", 0)) > 0
	_text(self, typeface, Vector2(left, top - 15.0), "历史成交", 21, INK)
	if following:
		var forecast_width := _forecast_x - _now_x
		_center_text(self, typeface, Vector2((_now_x + _forecast_x) * 0.5, top - 21.0),
			_fit_text(typeface, "未来区间", 20, forecast_width - 2.0), 20, FORECAST)
		var split_color := Color(MOBILE_LAST, 0.54) if has_trades else MOBILE_GUIDE
		draw_line(Vector2(_now_x, top), Vector2(_now_x, bottom), split_color, 1.4)
	_right_text(self, typeface, Vector2(right, top - 15.0),
		_fit_text(typeface, "筹码动能", 20, right - _profile_left - 2.0), 20, SECONDARY)
	draw_line(Vector2(_profile_left, top), Vector2(_profile_left, bottom), MOBILE_GUIDE)
	draw_line(Vector2(left, top), Vector2(right, top), MOBILE_GUIDE)
	draw_line(Vector2(left, bottom), Vector2(right, bottom), MOBILE_GUIDE)
	if has_trades:
		_phone_axes()


func _phone_axes() -> void:
	var levels := clampf(_plot.size.y / 105.0, 3.0, 5.0)
	var tick := _nice_price_step((_hi - _lo) / levels)
	var digits := _price_digits(tick)
	var price := ceilf(_lo / tick) * tick
	while price <= _hi + tick * 0.000001:
		var y := _y(price)
		draw_line(Vector2(_plot.position.x, y), Vector2(_plot.end.x, y), Color(MOBILE_GUIDE, 0.57))
		var label := _decimal(price, digits)
		var font_size := _axis_font_size(label)
		_right_text(self, mono, Vector2(_plot.position.x - 9.0, y + 6.0),
			_fit_text(mono, label, font_size, _plot.position.x - 13.0), font_size, MOBILE_AXIS)
		price += tick

	var axis_y := _plot.end.y + 25.0
	var font_size := 18
	var step := _time_step()
	var show_date := _span_ms >= 43_200_000
	var show_year := _span_ms >= 31_536_000_000
	var history_width := _now_x - _plot.position.x
	var start_label := _fit_text(mono, time_text(_start_ts, show_date, step < MS_MINUTE, show_year),
		font_size, history_width * 0.46)
	var end_label := _fit_text(mono, time_text(_end_ts, show_date, step < MS_MINUTE, show_year),
		font_size, history_width * 0.46)
	_text(self, mono, Vector2(_plot.position.x, axis_y), start_label, font_size, MOBILE_AXIS)
	_right_text(self, mono, Vector2(_now_x - 5.0, axis_y), end_label, font_size, MOBILE_AXIS)
	var t := ceili(float(_start_ts) / step) * step
	var label_right := _plot.position.x + _text_width(mono, start_label, font_size) + 10.0
	var label_limit := _now_x - _text_width(mono, end_label, font_size) - 14.0
	while t < _end_ts:
		var x := _x(t)
		if x > _plot.position.x + 1.0:
			draw_line(Vector2(x, _plot.position.y), Vector2(x, _plot.end.y), Color(MOBILE_GUIDE, 0.53))
		var label := time_text(t, show_date, step < MS_MINUTE, show_year)
		var half_width := _text_width(mono, label, font_size) * 0.5
		if x - half_width >= label_right and x + half_width <= label_limit:
			_text(self, mono, Vector2(x - half_width, axis_y), label, font_size, MOBILE_AXIS)
			label_right = x + half_width + 10.0
		t += step
	_right_text(self, typeface, Vector2(_plot.end.x, _plot.end.y + 25.0),
		_fit_text(typeface, "额 / 权重", 17, _plot.end.x - _profile_left), 17, MOBILE_AXIS)
	if following:
		var x := (_now_x + _forecast_x) * 0.5
		draw_line(Vector2(x, _plot.position.y), Vector2(x, _plot.end.y), Color(MOBILE_GUIDE, 0.5))
		_right_text(self, mono, Vector2(_forecast_x, axis_y), "+%dm" % (forecast_seconds / 60.0), font_size, FORECAST)
		if not scenario.get("points", []).is_empty():
			var probabilities: Dictionary = scenario.get("direction_probabilities", {})
			var note := "概率样本不足" if probabilities.is_empty() else "%s · 平 %s" % [
				"模拟" if simulated_tape else "历史", _probability_text(probabilities, "flat")]
			var width := _forecast_x - _now_x - 4.0
			if not probabilities.is_empty() and _text_width(typeface, note, 16) > width:
				note = "平 %s" % _probability_text(probabilities, "flat")
			_center_text(self, typeface, Vector2(x, _plot.end.y + 45.0),
				_fit_text(typeface, note, 16, width), 16, MOBILE_AXIS)


func _axes() -> void:
	var levels := clampf(_plot.size.y / 64.0, 4.0, 8.0) if _narrow_layout else (4.0 if _compact_layout else 7.0)
	var tick: float = _nice_price_step((_hi - _lo) / levels)
	var label_digits: int = _price_digits(tick)
	var price: float = ceilf(_lo / tick) * tick
	while price <= _hi + tick * 0.000001:
		var y: float = _y(price)
		draw_line(Vector2(_plot.position.x, y), Vector2(_plot.end.x, y), GRID)
		var label: String = _decimal(price, label_digits)
		var font_size := _axis_font_size(label)
		if _narrow_layout:
			label = _fit_text(mono, label, font_size, _plot.position.x - 12.0)
		_right_text(self, mono, Vector2(_plot.position.x - (8.0 if _narrow_layout else 11.0), y + 4), label, font_size, MUTED)
		price += tick
	if _narrow_layout:
		_narrow_time_axis()
		return
	var step: int = _time_step()
	var t: int = ceili(float(_start_ts) / step) * step
	var use_date: bool = _span_ms >= 43_200_000
	var use_year: bool = _span_ms >= 31_536_000_000
	_text(self, mono, Vector2(_plot.position.x, _plot.end.y + 23),
		time_text(_start_ts, use_date, step < 60_000, use_year), 12, MUTED)
	while t <= _end_ts:
		var x: float = _x(t)
		draw_line(Vector2(x, _plot.position.y), Vector2(x, _plot.end.y), GRID)
		if x > _plot.position.x + (157 if use_year else (112 if use_date else 72)) and x < _now_x - 47:
			_center_text(self, mono, Vector2(x, _plot.end.y + 19),
				time_text(t, use_date, step < 60_000, use_year), 12, MUTED)
		t += step
	if following:
		_center_text(self, mono, Vector2(_now_x, _plot.end.y + 19),
			time_text(_end_ts, use_date, _span_ms < 60_000, use_year), 12, FORECAST)
		var future_width: float = _forecast_x - _now_x
		var marks: Array = [1.0 / 3.0, 2.0 / 3.0, 1.0] if forecast_seconds == 900 else [0.5, 1.0]
		for i in marks:
			var x: float = lerpf(_now_x, _forecast_x, i)
			draw_line(Vector2(x, _plot.position.y), Vector2(x, _plot.end.y), Color("#283650"))
			if i == 1.0 or future_width * i > (92.0 if use_date else 55.0):
				var elapsed_seconds: int = roundi(forecast_seconds * i)
				var label: String = "+%d:%02d" % [elapsed_seconds / 60.0, elapsed_seconds % 60]
				_right_text(self, mono, Vector2(x + 3, _plot.end.y + 23), label, 12, FORECAST)
		var future_center := (_now_x + _profile_left) / 2.0
		var caption_y := _plot.end.y + (35.0 if _compact_layout else 41.0)
		_center_text(self, typeface, Vector2(future_center, caption_y), "未来独立刻度", 12, MUTED)
		if not scenario.get("points", []).is_empty():
			var probabilities: Dictionary = scenario.get("direction_probabilities", {})
			var basis: String = "模拟基准" if simulated_tape else "历史基准"
			var note: String = "概率样本不足" if probabilities.is_empty() else "%s · 持平 %s" % [
				basis, _probability_text(probabilities, "flat")]
			_center_text(self, typeface, Vector2(future_center, caption_y + 15.0), note, 11, MUTED)
	var label_y := _plot.end.y + (39.0 if _compact_layout else 45.0)
	_text(self, mono, Vector2(_plot.position.x, label_y), "UTC", 11, MUTED)
	_right_text(self, typeface, Vector2(_plot.end.x, label_y), "成交额 / 衰减权重", 12, MUTED)


func _narrow_time_axis() -> void:
	var step := _time_step()
	var show_date := _span_ms >= 43_200_000
	var show_year := _span_ms >= 31_536_000_000
	var axis_y := _plot.end.y + 23.0
	var history_width := _now_x - _plot.position.x
	var start_label := _fit_text(mono, time_text(_start_ts, show_date, step < MS_MINUTE, show_year), 14, history_width * 0.47)
	var end_label := _fit_text(mono, time_text(_end_ts, show_date, step < MS_MINUTE, show_year), 14, history_width * 0.47)
	_text(self, mono, Vector2(_plot.position.x, axis_y), start_label, 14, MUTED)
	_right_text(self, mono, Vector2(_now_x - 4.0, axis_y), end_label, 14, FORECAST if following else MUTED)
	var label_right := _plot.position.x + _text_width(mono, start_label, 14) + 8.0
	var label_limit := _now_x - _text_width(mono, end_label, 14) - 12.0
	var t := ceili(float(_start_ts) / step) * step
	while t < _end_ts:
		var x := _x(t)
		draw_line(Vector2(x, _plot.position.y), Vector2(x, _plot.end.y), GRID)
		var label := time_text(t, show_date, step < MS_MINUTE, show_year)
		var half_width := _text_width(mono, label, 14) * 0.5
		if x - half_width >= label_right and x + half_width <= label_limit:
			_text(self, mono, Vector2(x - half_width, axis_y), label, 14, MUTED)
			label_right = x + half_width + 8.0
		t += step
	_text(self, mono, Vector2(_plot.position.x, _plot.end.y + 48.0), "UTC", 12, MUTED)
	_right_text(self, typeface, Vector2(_plot.end.x - 2, _plot.end.y + 48.0),
		_fit_text(typeface, "成交额 / 权重", 13, _plot.end.x - _profile_left - 4.0), 13, MUTED)
	if not following:
		return

	var marks: Array = [1.0 / 3.0, 2.0 / 3.0, 1.0] if forecast_seconds == 900 else [0.5, 1.0]
	var final_label := "+%dm" % (forecast_seconds / 60.0)
	var final_left := _forecast_x - _text_width(mono, final_label, 14)
	label_right = _now_x + 4.0
	for mark: float in marks:
		var x := lerpf(_now_x, _forecast_x, mark)
		draw_line(Vector2(x, _plot.position.y), Vector2(x, _plot.end.y), Color("#283650"))
		var elapsed := roundi(forecast_seconds * mark)
		var label := "+%dm" % (elapsed / 60.0) if elapsed % 60 == 0 else "+%d:%02d" % [elapsed / 60.0, elapsed % 60]
		if mark == 1.0 or (x - _text_width(mono, label, 14) >= label_right and x <= final_left - 7.0):
			_right_text(self, mono, Vector2(x, axis_y), label, 14, FORECAST)
			label_right = x + 7.0
	var center := (_now_x + _forecast_x) * 0.5
	var future_width := _forecast_x - _now_x - 4.0
	_center_text(self, typeface, Vector2(center, _plot.end.y + 41.0),
		_fit_text(typeface, "未来独立刻度", 13, future_width), 13, MUTED)
	if not scenario.get("points", []).is_empty():
		var probabilities: Dictionary = scenario.get("direction_probabilities", {})
		var note := "概率样本不足" if probabilities.is_empty() else "%s · 平 %s" % [
			"模拟" if simulated_tape else "历史", _probability_text(probabilities, "flat")]
		_center_text(self, typeface, Vector2(center, _plot.end.y + 58.0),
			_fit_text(typeface, note, 12, future_width), 12, MUTED)


func _history_cells() -> void:
	var cell_width: float = (_now_x - _plot.position.x) / int(frame.columns)
	var cell_height: float = absf(_y(float(frame.min_price) + float(frame.price_step)) - _y(float(frame.min_price)))
	var reference: float = maxf(1.0, float(frame.max_cell_volume))
	for cell: Dictionary in frame.cells:
		var x: float = _plot.position.x + (float(cell.column) + 0.5) * cell_width
		var y: float = _y(cell.price)
		var weight: float = clampf(pow(float(cell.volume) / reference, 0.34), 0.0, 1.0)
		var shares: float = float(cell.volume)
		var tint: Color = BUY if cell.buy >= cell.sell else SELL
		if cell.unknown > maxf(cell.buy, cell.sell):
			tint = UNKNOWN
		draw_rect(Rect2(x - cell_width * 0.46, y - cell_height * 0.45, cell_width * 0.92, cell_height * 0.9),
			Color(tint, 0.07 + weight * (0.42 if mobile_presentation else 0.33)))
		var stroke: float = clampf(cell_height * 0.23, 1.2 if mobile_presentation else 0.86,
			2.55 if mobile_presentation else 2.0)
		if cell.buy > 0:
			var buy_width: float = maxf(0.75, cell_width * 0.92 * sqrt(float(cell.buy) / shares))
			draw_rect(Rect2(x - buy_width / 2.0, y - stroke, buy_width, stroke), Color(BUY, 0.25 + weight * 0.75))
		if cell.sell > 0:
			var sell_width: float = maxf(0.75, cell_width * 0.92 * sqrt(float(cell.sell) / shares))
			draw_rect(Rect2(x - sell_width / 2.0, y + 0.35, sell_width, stroke), Color(SELL, 0.25 + weight * 0.75))
		if cell.unknown > 0:
			var unknown_width: float = maxf(0.75, cell_width * 0.85 * sqrt(float(cell.unknown) / shares))
			draw_rect(Rect2(x - unknown_width / 2.0, y - 0.25, unknown_width, 0.75), Color(UNKNOWN, 0.19 + weight * 0.60))


func _cache_phone_trade_path() -> void:
	# Each point is the last actual execution in an occupied time bucket.
	var points := PackedVector2Array()
	var last_column := -2
	for column: Dictionary in frame.flow:
		var trade: Dictionary = model.trade_at_or_before(int(column.last_ts))
		if trade.is_empty():
			continue
		if int(column.column) > last_column + 1:
			if points.size() > 1:
				_phone_trace_segments.append(points)
			points = PackedVector2Array()
		points.append(Vector2(_x(int(trade.ts)), _y(float(trade.price))))
		last_column = int(column.column)
	if points.size() > 1:
		_phone_trace_segments.append(points)


func _profile() -> void:
	var max_notional: float = 0.0
	for row: Dictionary in frame.profile:
		max_notional = maxf(max_notional, row.notional)
	var max_weight: float = frame.max_profile_retained
	if max_notional <= 0:
		return
	var right: float = _plot.end.x - 6.0
	var width: float = _plot.end.x - _profile_left - 13.0
	var row_height: float = absf(_y(float(frame.min_price) + float(frame.price_step)) - _y(float(frame.min_price)))
	for row: Dictionary in frame.profile:
		var y: float = _y(row.price)
		var extent: float = float(row.notional) / max_notional * width
		if extent <= 0.0:
			continue
		var weighted: float = float(row.retained) / maxf(0.00001, max_weight) * width
		var hue: Color = UNKNOWN
		if row.buy + row.sell > 0:
			hue = SELL.lerp(BUY, float(row.buy) / (row.buy + row.sell))
		draw_rect(Rect2(right - extent, y - row_height * 0.38, extent, row_height * 0.76), Color(hue, 0.27))
		draw_rect(Rect2(right - weighted, y - minf(0.75, row_height * 0.18), weighted, minf(1.5, row_height * 0.36)),
			Color(hue, 0.87))


func _projection() -> void:
	var points: Array = scenario.get("points", [])
	if points.size() < 2:
		var hint := _projection_hint()
		var center := Vector2((_now_x + _forecast_x) * 0.5, _plot.get_center().y)
		if _narrow_layout or mobile_presentation:
			var font_size := 18 if mobile_presentation else 14
			var lines := _wrap_text(typeface, hint, font_size, _forecast_x - _now_x - 7.0)
			for i in lines.size():
				_center_text(self, typeface, center + Vector2(0, (i - (lines.size() - 1) * 0.5) * (font_size + 5.0)),
					lines[i], font_size, MOBILE_AXIS if mobile_presentation else MUTED)
		else:
			_center_text(self, typeface, center, hint, 13, MUTED)
		return
	var upper := PackedVector2Array()
	var lower := PackedVector2Array()
	var mid := PackedVector2Array()
	var split := PackedVector2Array()
	var anchor: float = float(points[0].mid)
	for point: Dictionary in points:
		var x: float = _future_map(point.ts)
		upper.push_back(Vector2(x, _y(point.high)))
		lower.push_back(Vector2(x, _y(point.low)))
		mid.push_back(Vector2(x, _y(point.mid)))
		split.push_back(Vector2(x, _y(clampf(anchor, point.low, point.high))))
	var last_index: int = upper.size() - 1
	_projection_half(upper, split, FORECAST_UP)
	_projection_half(lower, split, FORECAST_DOWN)
	draw_polyline(mid, FORECAST, 2.3 if mobile_presentation else 1.8, true)
	draw_circle(mid[last_index], 4.0 if mobile_presentation else 3.1, FORECAST, true, -1.0, true)

	var probabilities: Dictionary = scenario.get("direction_probabilities", {})
	if mobile_presentation and probabilities.is_empty():
		return
	var split_y: float = split[last_index].y
	var min_offset := 34.0 if mobile_presentation else 28.0
	var up_y: float = minf(lerpf(upper[last_index].y, split_y, 0.5), split_y - min_offset)
	var down_y: float = maxf(lerpf(lower[last_index].y, split_y, 0.5), split_y + min_offset)
	_projection_badge(("涨 " if mobile_presentation else "上涨 ") + _probability_text(probabilities, "up"), up_y, FORECAST_UP)
	_projection_badge(("跌 " if mobile_presentation else "下跌 ") + _probability_text(probabilities, "down"), down_y, FORECAST_DOWN)


func _projection_half(edge: PackedVector2Array, split: PackedVector2Array, color: Color) -> void:
	var last: int = edge.size() - 1
	if edge[last].distance_to(split[last]) > 0.01:
		var polygon: PackedVector2Array = edge.duplicate()
		for i in range(last, 0, -1):
			polygon.push_back(split[i])
		draw_colored_polygon(polygon, Color(color, 0.23 if mobile_presentation else 0.18))
	draw_polyline(edge, Color(color, 0.84 if mobile_presentation else 0.70),
		1.55 if mobile_presentation else 1.1, true)


func _projection_badge(label: String, y: float, color: Color) -> void:
	if mobile_presentation:
		_phone_probability_badge(label, y, color)
		return
	var font_size := 15 if _narrow_layout else 13
	var inset := 7.0 if _narrow_layout else 10.0
	var x: float = _forecast_x - (5.0 if _narrow_layout else 8.0)
	if _narrow_layout:
		var text_space := x - _now_x - inset * 2.0 - 3.0
		if _text_width(typeface, label, font_size) > text_space:
			label = label.replace("上涨", "涨").replace("下跌", "跌")
		label = _fit_text(typeface, label, font_size, text_space)
		if label.is_empty():
			return
	var width: float = _text_width(typeface, label, font_size) + inset * 2.0
	var center: float = clampf(y, _plot.position.y + 16.0, _plot.end.y - 16.0)
	var badge := Rect2(x - width, center - 12.0, width, 24.0)
	draw_rect(badge, Color("#131c28"))
	draw_rect(badge, Color(color, 0.37), false, 1.0)
	_right_text(self, typeface, Vector2(x - inset, center + 4.0), label, font_size, color)


func _phone_probability_badge(label: String, y: float, color: Color) -> void:
	var right := _forecast_x - 5.0
	var text_space := right - _now_x - 16.0
	var font_size := 20
	while font_size > 16 and _text_width(typeface, label, font_size) > text_space:
		font_size -= 1
	if _text_width(typeface, label, font_size) > text_space:
		label = label.get_slice(" ", 1)
	label = _fit_text(typeface, label, font_size, text_space)
	if label.is_empty():
		return
	var width := _text_width(typeface, label, font_size) + 15.0
	var center := clampf(y, _plot.position.y + 20.0, _plot.end.y - 20.0)
	var box := Rect2(right - width, center - 16.0, width, 32.0)
	_phone_chip_box(box, Color("#172036", 0.94).lerp(Color(color, 0.94), 0.10), Color(color, 0.51))
	_right_text(self, typeface, Vector2(right - 7.0, center + font_size * 0.32), label, font_size, color)


func _phone_chip_box(box: Rect2, background: Color, border: Color) -> void:
	var style := StyleBoxFlat.new()
	style.bg_color = background
	style.border_color = border
	style.set_border_width_all(1)
	style.set_corner_radius_all(6)
	draw_style_box(style, box)


func _projection_hint() -> String:
	var hint: String = unavailable_message if not allow_forecast else scenario.get("reason", "")
	return "等待足够的近期成交" if hint.is_empty() else hint


func _probability_text(probabilities: Dictionary, side: String) -> String:
	return "%.2f%%" % (float(probabilities[side]) * 100.0) if probabilities.has(side) else "—"


func _latest_marker() -> void:
	var trade := latest_trade_snapshot
	if trade.is_empty():
		return
	var y: float = _y(trade.price)
	var x: float = _now_x
	if mobile_presentation:
		draw_dashed_line(Vector2(_plot.position.x, y), Vector2(_plot.end.x, y), Color(MOBILE_LAST, 0.42), 1.1, 6.0)
		draw_circle(Vector2(x, y), 8.0, Color("#102331"), true, -1.0, true)
		draw_circle(Vector2(x, y), 5.0, MOBILE_LAST, true, -1.0, true)
		_phone_price_chip(trade.price, y)
		return
	draw_dashed_line(Vector2(_plot.position.x, y), Vector2(x - 7, y), Color("#4a645f"), 1.0, 4.0)
	draw_circle(Vector2(x, y), 7.0, Color("#192b38"), true, -1.0, true)
	draw_circle(Vector2(x, y), 4.5, Color("#65e0bc"), true, -1.0, true)
	var price_tag: String = price_text(trade.price)
	var font_size := _axis_font_size(price_tag)
	if _narrow_layout:
		price_tag = _fit_text(mono, price_tag, font_size, _plot.position.x - 15.0)
	draw_rect(Rect2(4, y - 10, _plot.position.x - 6, 20), Color("#203e3b"))
	_right_text(self, mono, Vector2(_plot.position.x - 9, y + 4), price_tag, font_size, Color("#83ebcb"))


func _phone_price_chip(price: float, y: float) -> void:
	var label := price_text(price)
	var right := _now_x - 12.0
	var font_size := 18
	var available := right - _plot.position.x - 22.0
	while font_size > 14 and _text_width(mono, label, font_size) > available:
		font_size -= 1
	label = _fit_text(mono, label, font_size, available)
	if label.is_empty():
		return
	var top := _plot.position.y + 18.0
	var bottom := _plot.end.y - 18.0
	var center := clampf(y - 22.0 if y >= top + 22.0 else y + 22.0, top, bottom)
	var width := _text_width(mono, label, font_size) + 16.0
	_phone_chip_box(Rect2(right - width, center - 15.0, width, 30.0), Color("#153334"), Color(MOBILE_LAST, 0.44))
	_right_text(self, mono, Vector2(right - 8.0, center + font_size * 0.32), label, font_size, MOBILE_LAST)


func paint_pointer(surface: Control) -> void:
	if _pointer.x < 0 or not _plot.has_point(_pointer) or int(frame.get("count", 0)) == 0 or _drag_active:
		return
	var intercept: float = _lo + (_hi - _lo) * (1.0 - inverse_lerp(_plot.position.y, _plot.end.y, _pointer.y))
	var row: int = floori((intercept - float(frame.min_price)) / float(frame.price_step))
	var tx := _pointer.x
	var ty := _pointer.y
	var title: String
	var lines: Array[String] = []
	if _pointer.x >= _profile_left:
		var profile: Dictionary = _profiles_at.get(row, {})
		title = "筹码估计  %s" % price_text(float(profile.get("price", intercept)))
		if not profile.is_empty():
			lines = ["价位成交  %s" % _quantity_with_unit(profile.volume),
				"主动买 / 卖  %s / %s" % [quantity(profile.buy), quantity(profile.sell)],
				"衰减权重  %s" % _quantity_with_unit(profile.retained),
				"价位成交额  %s %s" % [quantity(profile.get("notional", 0)), price_unit]]
			if profile.inferred > 0:
				lines.append("其中方向估算  %s" % _quantity_with_unit(profile.inferred))
		if row >= 0 and row < int(frame.rows):
			lines.append_array(_profile_activity_lines(profile))
	elif _pointer.x < _now_x:
		var offset: float = inverse_lerp(_plot.position.x, _now_x, _pointer.x)
		var time: int = _start_ts + roundi(offset * _span_ms)
		var column: int = clampi(floori(offset * int(frame.columns)), 0, int(frame.columns) - 1)
		var cell: Dictionary = _cells_at.get(Vector2i(column, row), {})
		title = "%s UTC  /  %s" % [time_text(time, _span_ms > 43_200_000, true, _span_ms >= 31_536_000_000),
			price_text(float(cell.get("price", intercept)))]
		if not cell.is_empty():
			tx = _plot.position.x + (column + 0.5) / int(frame.columns) * (_now_x - _plot.position.x)
			ty = _y(cell.price)
			lines = ["%d 笔成交  /  %s" % [cell.count, _quantity_with_unit(cell.volume)],
				"主动买 / 卖  %s / %s" % [quantity(cell.buy), quantity(cell.sell)],
				"方向未知  %s" % _quantity_with_unit(cell.unknown)]
			if cell.inferred > 0:
				lines.append("其中方向估算  %s" % _quantity_with_unit(cell.inferred))
			var trade: Dictionary = model.trade_near(time)
			if not trade.is_empty() and absi(int(trade.ts) - time) < _span_ms / float(frame.columns) / 2.0:
				if absi(floori((float(trade.price) - float(frame.min_price)) / float(frame.price_step)) - row) <= 1:
					lines.append("附近成交  %s × %s" % [price_text(trade.price), quantity(trade.size)])
	else:
		var points: Array = scenario.get("points", [])
		if points.is_empty():
			if _narrow_layout or mobile_presentation:
				_tooltip(surface, "未来情景", [_projection_hint()])
			return
		var fraction: float = clampf(inverse_lerp(_now_x, _forecast_x, _pointer.x), 0.0, 1.0)
		var point: Dictionary = points[roundi(fraction * (points.size() - 1))]
		tx = _future_map(point.ts)
		ty = _y(point.mid)
		title = "%s UTC  /  情景" % time_text(point.ts, false, true)
		var price_digits: int = _price_digits(float(points.front().mid))
		lines = ["最新价基线  %s" % price_text(point.mid),
			"上下沿  %s / %s" % [_decimal(point.high, price_digits), _decimal(point.low, price_digits)]]
		var probabilities: Dictionary = scenario.get("direction_probabilities", {})
		if not probabilities.is_empty():
			lines.append("%d 分钟末端  涨 %s / 跌 %s / 平 %s" % [forecast_seconds / 60.0,
				_probability_text(probabilities, "up"), _probability_text(probabilities, "down"),
				_probability_text(probabilities, "flat")])
			var source_name: String = "模拟历史基准" if simulated_tape else "历史基准概率"
			if probabilities.get("source") == "anthropic_archive":
				source_name = "Anthropic 历史基准"
			lines.append("%s · %d 个样本" % [source_name, int(probabilities.count)])
			lines.append("相对最新价 · 包含区间外的到期价")
		else:
			lines.append("历史涨跌概率样本不足")
		if scenario.has("interval_test_coverage"):
			var method: String = "OKX 现货 · 短期与 30 分钟波动" if scenario.get("interval_source") == "okx_spot" \
				else "本合约 · 近 %d 分钟波动" % scenario.interval_lookback_min
			lines.append(method)
			lines.append("%d 分钟端点留出覆盖  %.1f%%  ·  %d 次" % [
				forecast_seconds / 60.0, float(scenario.interval_test_coverage) * 100.0, scenario.interval_test_count])
		elif interval_applies_to_market:
			lines.append("美股样本端点覆盖目标  %.0f%%" % (100.0 * float(scenario.interval_target)))
		else:
			lines.append("参考区间参数来自美股样本")
	surface.draw_dashed_line(Vector2(_plot.position.x, ty), Vector2(_plot.end.x, ty), Color("#647e91"), 1.0, 4.0)
	if tx < _profile_left:
		surface.draw_dashed_line(Vector2(tx, _plot.position.y), Vector2(tx, _plot.end.y), Color("#647e91"), 1.0, 4.0)
		surface.draw_circle(Vector2(tx, ty), 2.6, INK, true, -1.0, true)
	_tooltip(surface, title, lines)


func _profile_activity_lines(profile: Dictionary) -> Array[String]:
	var activity: Dictionary = frame.profile_activity
	var recent_ms: int = activity.recent_ms
	var previous_ms: int = activity.previous_ms
	var recent: float = profile.get("recent_notional", 0.0)
	var previous: float = profile.get("previous_notional", 0.0)
	var recent_text := "%s %s" % [quantity(recent), price_unit] if recent_ms > 0 or recent > 0.0 else "—"
	var lines: Array[String] = ["近 5 分钟成交额  " + recent_text.strip_edges()]
	if recent_ms > 0 or recent > 0.0:
		var buy: float = profile.get("recent_buy_notional", 0.0)
		var sell: float = profile.get("recent_sell_notional", 0.0)
		lines.append("已标主动买 / 卖成交额  %s / %s" % [
			quantity(buy), quantity(sell)])
	var recent_rate := quantity(recent * MS_MINUTE / recent_ms) if recent_ms > 0 else "—"
	var previous_rate := quantity(previous * MS_MINUTE / previous_ms) if previous_ms > 0 else "—"
	var comparison := ""
	if recent_ms == 5 * MS_MINUTE and previous_ms == 25 * MS_MINUTE and previous > 0.0:
		comparison = "  ·  %.2f 倍" % (recent * previous_ms / (previous * recent_ms))
	lines.append("每分钟成交额 · 近段 / 前段  %s / %s%s" % [recent_rate, previous_rate, comparison])
	lines.append("可用成交跨度  %s / 5:00 · %s / 25:00" % [
		_duration_text(recent_ms), _duration_text(previous_ms)])
	return lines


static func _duration_text(milliseconds: int) -> String:
	if milliseconds > 0 and milliseconds < 1_000:
		return "<1 秒"
	var seconds := floori(milliseconds / 1_000.0)
	return "%d:%02d" % [floori(seconds / 60.0), seconds % 60]


func _tooltip(surface: Control, title: String, lines: Array[String]) -> void:
	var small_screen := mobile_presentation or _narrow_layout
	var font_size := 20 if mobile_presentation else (16 if _narrow_layout else 13)
	var line_height := 27.0 if mobile_presentation else (24.0 if _narrow_layout else 20.0)
	var w: float = maxf(146.0, _text_width(typeface, title, font_size) + 28)
	for line: String in lines:
		w = maxf(w, _text_width(typeface, line, font_size) + 28)
	var h: float = 36 + lines.size() * line_height
	if small_screen:
		w = minf(w, maxf(1.0, size.x - 14.0))
	# A tall profile tooltip can extend above a compact chart into the summary area.
	var last_y := size.y - h - 7.0
	var target_x := _pointer.x - w * 0.5 if small_screen else _pointer.x + 15.0
	var target_y := _pointer.y + 14.0
	if small_screen and target_y > last_y:
		target_y = _pointer.y - h - 14.0
	var origin := Vector2(clampf(target_x, 6, size.x - w - 7), clampf(target_y, minf(6.0, last_y), last_y))
	var box := Rect2(origin, Vector2(w, h))
	surface.draw_rect(box, Color("#182733"))
	surface.draw_rect(box, Color("#4b626f"), false, 1.0)
	_text(surface, typeface, origin + Vector2(13, 22),
		_fit_text(typeface, title, font_size, w - 26.0) if small_screen else title, font_size, INK)
	for i in lines.size():
		var line := _fit_text(typeface, lines[i], font_size, w - 26.0) if small_screen else lines[i]
		_text(surface, typeface, origin + Vector2(13, 43 + line_height * i), line, font_size, SECONDARY)


func _x(ts: int) -> float:
	return lerpf(_plot.position.x, _now_x, clampf(float(ts - _start_ts) / maxi(1, _end_ts - _start_ts), 0.0, 1.0))


func _future_map(ts: int) -> float:
	return lerpf(_now_x, _forecast_x, clampf(float(ts - _end_ts) / (forecast_seconds * 1000.0), 0.0, 1.0))


func _y(price: float) -> float:
	return lerpf(_plot.end.y, _plot.position.y, clampf(inverse_lerp(_lo, _hi, price), 0.0, 1.0))


func _time_step() -> int:
	var distance := 115.0 if mobile_presentation else (89.0 if _narrow_layout else 108.0)
	var minimum := 3.0 if mobile_presentation else 4.0
	var target: float = _span_ms / maxf(minimum, (_now_x - _plot.position.x) / distance)
	for candidate: int in [1_000, 2_000, 5_000, 10_000, 15_000, 30_000, 60_000, 120_000, 180_000,
		300_000, 600_000, 900_000, 1_800_000, 3_600_000, 7_200_000, 14_400_000, 21_600_000, 43_200_000,
		86_400_000, 172_800_000, 345_600_000, 604_800_000, 1_209_600_000, 2_592_000_000]:
		if candidate >= target:
			return candidate
	return maxi(2_592_000_000, ceili(target / 2_592_000_000) * 2_592_000_000)


func _nice_price_step(target: float) -> float:
	var magnitude: float = pow(10.0, floorf(log(maxf(target, 0.00000001)) / log(10.0)))
	for multiple: float in [1.0, 2.0, 2.5, 5.0]:
		if multiple * magnitude >= target:
			return multiple * magnitude
	return magnitude * 10.0


func _text(surface: Control, font: Font, position: Vector2, text: String, font_size: int, color: Color) -> void:
	surface.draw_string(font, position, text, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size, color)


func _center_text(surface: Control, font: Font, position: Vector2, text: String, font_size: int, color: Color) -> void:
	var w: float = font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size).x
	_text(surface, font, position + Vector2(-w / 2.0, font_size * 0.31), text, font_size, color)


func _right_text(surface: Control, font: Font, position: Vector2, text: String, font_size: int, color: Color) -> void:
	var w: float = font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size).x
	_text(surface, font, position - Vector2(w, 0), text, font_size, color)


func _text_width(font: Font, text: String, font_size: int) -> float:
	return font.get_string_size(text, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size).x


func _fit_text(font: Font, text: String, font_size: int, width: float) -> String:
	if _text_width(font, text, font_size) <= width:
		return text
	if _text_width(font, "…", font_size) > width:
		return ""
	var end := text.length() - 1
	while end > 0 and _text_width(font, text.left(end) + "…", font_size) > width:
		end -= 1
	return text.left(end).strip_edges() + "…"


func _wrap_text(font: Font, text: String, font_size: int, width: float) -> PackedStringArray:
	var lines := PackedStringArray()
	var line := ""
	for index in text.length():
		var character := text.substr(index, 1)
		if not line.is_empty() and _text_width(font, line + character, font_size) > width:
			lines.append(line.strip_edges())
			line = ""
		line += character
	if not line.is_empty():
		lines.append(line.strip_edges())
	return lines


func _axis_font_size(label: String) -> int:
	if mobile_presentation:
		var font_size := 18
		while font_size > 13 and _text_width(mono, label, font_size) > _plot.position.x - 13.0:
			font_size -= 1
		return font_size
	if _narrow_layout:
		var font_size := 15
		while font_size > 10 and _text_width(mono, label, font_size) > _plot.position.x - 15.0:
			font_size -= 1
		return font_size
	return 12 if label.length() <= 9 else 10


static func time_text(ts: int, date: bool = false, seconds: bool = false, year: bool = false) -> String:
	var part: Dictionary = Time.get_datetime_dict_from_unix_time(floori(float(ts) / 1000.0))
	var value: String = "%02d:%02d" % [part.hour, part.minute]
	if seconds:
		value += ":%02d" % part.second
	if date:
		value = "%02d/%02d %s" % [part.month, part.day, value]
	if year:
		value = "%04d/%s" % [part.year, value]
	return value


static func _decimal(v: float, digits: int) -> String:
	return ("%." + str(digits) + "f") % v


static func price_text(value: float) -> String:
	return _decimal(value, _price_digits(value))


static func _price_digits(value: float) -> int:
	for digits in range(2, 8):
		var units: float = value * pow(10.0, digits)
		if absf(units - roundf(units)) < 0.00001:
			return digits
	return 8


static func quantity(value: float) -> String:
	if absf(value) >= 100_000_000.0:
		return "%.2f 亿" % (value / 100_000_000.0)
	if absf(value) >= 10_000.0:
		return "%.2f 万" % (value / 10_000.0)
	if value == roundf(value):
		return "%d" % roundi(value)
	if absf(value) < 0.00000001:
		return String.num_scientific(value)
	return String.num(value, 8 if absf(value) < 1.0 else 4)


func _quantity_with_unit(value: float) -> String:
	return ("%s %s" % [quantity(value), amount_unit]).strip_edges()
