extends Control

const TapeChart := preload("res://ui/tape_chart.gd")
const MarketModel := preload("res://data/market_model.gd")
const InstrumentCatalog := preload("res://data/instrument_catalog.gd")
const WatchList := preload("res://data/watch_list.gd")
const WatchMonitor := preload("res://data/watch_monitor.gd")
const AndroidNotifications := preload("res://data/android_notifications.gd")
const OKXNetworkSettings := preload("res://data/okx_network_settings.gd")
const OKXHTTPFallback := preload("res://data/okx_http_fallback.gd")
const OKXFeed := preload("res://data/okx_feed.gd")
const TradingPilot := preload("res://data/trading_pilot.gd")
const FastGuidance := preload("res://data/fast_guidance.gd")

const BG := Color("#0a1118")
const PANEL := Color("#0d161e")
const INK := Color("#e5eef5")
const TEXT := Color("#a5b5c4")
const MUTED := Color("#8297aa")
const EDGE := Color("#233541")
const BUY := Color("#36d8af")
const SELL := Color("#ff896f")
const BLUE := Color("#a8b9ff")
const AMBER := Color("#e9be78")
const PHONE_SURFACE := Color("#111e29")
const PHONE_LINE := Color("#29404d")
const PHONE_CONTROL := Color("#172833")
const MODES := {"demo": "模拟", "live": "实时", "replay": "回放"}
const BROWSER_MARKET := InstrumentCatalog.CRYPTO
const OKX_STOCKS := "okx_stocks"
const OKX_OPTIONS := "options"
const MARKET_LABELS := {BROWSER_MARKET: "虚拟币", OKX_STOCKS: "股票", OKX_OPTIONS: "期权"}
const MARKET_SEARCH := {BROWSER_MARKET: "搜索币名或交易对", OKX_STOCKS: "搜索股票简称或合约代码",
	OKX_OPTIONS: "搜索标的或期权合约代码"}
const DEFAULT_PROVIDER := "okx"
const DEFAULT_SYMBOL := "BTC-USDT"
const PILOT_SYMBOL := "NVDA-USDT-SWAP"
const PILOT_HORIZON_SECONDS := 900
const PORTRAIT_SIZE := Vector2i(720, 1280)
const PORTRAIT_CARD_HEIGHT := 65
const DEFAULT_WATCH_SYMBOLS := [DEFAULT_SYMBOL, "ETH-USDT", "SOL-USDT", "XRP-USDT"]
const LIVE_PROVIDERS := [
	{"id": "alpaca", "name": "Alpaca 美股", "script": "res://data/feed.gd"},
	{"id": "ashare", "name": "富途 A 股", "script": "res://data/ashare_feed.gd"},
	{"id": "okx", "name": "OKX 行情", "script": "res://data/okx_feed.gd"},
]

var model := MarketModel.new()
var catalog := InstrumentCatalog.new()
var watch_list := WatchList.new()
var watch_monitor := WatchMonitor.new()
var trading_pilot := TradingPilot.new()
var fast_guidance := FastGuidance.new()
var chart: Control
var source: Node
var mode := "demo"
var symbol := "DEMO"
var selected_instrument: Dictionary = {}
var visible_instruments: Array[Dictionary] = []
var status_label: Label
var mode_label: Label
var section_symbol: Label
var section_name: Label
var quote_value: Label
var quote_detail: Label
var last_price_value: Label
var last_price_detail: Label
var volume_value: Label
var volume_detail: Label
var pressure_value: Label
var pressure_detail: Label
var trend_value: Label
var trend_detail: Label
var coverage_label: Label
var follow_button: Button
var search_input: LineEdit
var market_heading: Label
var market_cards: Container
var replay_controls: HBoxContainer
var connect_button: Button
var _projection_selector: OptionButton
var _pilot_horizon_selector: OptionButton
var pause_button: Button
var replay_speed: OptionButton
var open_file: FileDialog

var chinese: SystemFont
var mono: SystemFont
var _view_buttons: Dictionary = {}
var _source_buttons: Dictionary = {}
var _last_selection: Dictionary = {}
var _history_info: Dictionary = {}
var _notice := ""
var _dirty := true
var _elapsed := 0.0
var _replay_finished := false
var _replay_asset: Dictionary = {}
var _gap_issue := false
var _live_dataset := ""
var _replay_path := ""
var _prices_unit := ""
var _amount_unit := "股"
var _quote_size_unit := "股"
var _crypto_catalog_requested := false
var _browser_market := BROWSER_MARKET
var _market_buttons: Dictionary = {}
var _catalog_states: Dictionary = {}
var _catalog_requests: Dictionary = {}
var _pending_market_selection := ""
var _watch_button: Button
var _section_star: Button
var _watch_popup: PopupPanel
var _watch_rows: VBoxContainer
var _watch_last_alert: Label
var _notification_test_status: Label
var _notification_test_pending := false
var _watch_states: Dictionary = {}
var _cross_market_label: Label
var _compact_ui := false
var _portrait_ui := false
var _live_only := false
var _mobile_chart_panel: PanelContainer
var _mobile_picker: PanelContainer
var _mobile_details: Control
var _mobile_quick_buttons: Dictionary = {}
var _mobile_quick_row: HBoxContainer
var _mobile_price_unit: Label
var _mobile_network: PanelContainer
var _network_relay: LineEdit
var _network_ws_label: Label
var _network_http_label: Label
var _network_probe_label: Label
var _network_probe: HTTPRequest
var _network_feedback: Label
var _network_settings: Dictionary = {}
var _connection_health: Dictionary = {}
var _http_market_state: Dictionary = {}
var _sampled_model := MarketModel.new()
var _pilot_bar: MarginContainer
var _pilot_status: Label
var _pilot_expiry: Label
var _pilot_details: Label
var _pilot_snapshot: Dictionary = {}
var _fast_snapshot: Dictionary = {}
var _pilot_foreground := true


func _ready() -> void:
	var android := OS.has_feature("android")
	_live_only = android
	if android:
		var window := get_window()
		window.content_scale_size = PORTRAIT_SIZE
		window.content_scale_mode = Window.CONTENT_SCALE_MODE_CANVAS_ITEMS
		window.content_scale_aspect = Window.CONTENT_SCALE_ASPECT_EXPAND
		get_tree().on_request_permissions_result.connect(_on_android_notification_permission)
		get_tree().quit_on_go_back = false
	else:
		DisplayServer.window_set_min_size(Vector2i(1060, 740))
	var viewport_size := get_viewport_rect().size
	_portrait_ui = android or viewport_size.x < viewport_size.y
	_make_theme()
	_make_ui()
	add_child(watch_monitor)
	if _live_only:
		_network_settings = OKXNetworkSettings.load_settings()
		watch_monitor.set_okx_endpoints(OKXNetworkSettings.endpoints(_network_settings))
	watch_list.changed.connect(_on_watch_list_changed)
	watch_monitor.state_changed.connect(_update_watch_state)
	watch_monitor.alerts.alert_received.connect(_on_watch_alert)
	watch_monitor.cross_changed.connect(set_cross_market_status)
	_on_watch_list_changed()
	if not _crypto_catalog_requested:
		_request_crypto_catalog()
	var args: PackedStringArray = OS.get_cmdline_user_args()
	var requested_provider := DEFAULT_PROVIDER
	if not _live_only:
		for arg: String in args:
			if arg.begins_with("--provider="):
				requested_provider = arg.trim_prefix("--provider=").to_lower()
	for arg: String in args:
		if arg.begins_with("--live="):
			var provider_index: int = _provider_index(requested_provider)
			if provider_index < 0:
				_apply_mode("demo", false)
				_set_status("未知行情源。可用 alpaca、ashare 或 okx。")
			else:
				var code := arg.trim_prefix("--live=").strip_edges().to_upper()
				var category := InstrumentCatalog.CRYPTO if requested_provider == "okx" else InstrumentCatalog.STOCKS
				var instrument := {"symbol": code, "name": "", "provider": requested_provider, "market": category}
				for result: Dictionary in catalog.search(category, code):
					if result.provider == requested_provider:
						instrument = result
						break
				_select_instrument(instrument)
			return
		if not _live_only and arg.begins_with("--csv="):
			_apply_mode("replay", false)
			_start_replay(arg.trim_prefix("--csv="))
			return
	var default_instrument: Dictionary = catalog.search(BROWSER_MARKET, DEFAULT_SYMBOL).front()
	_select_instrument(default_instrument)
	var defaults: Array[Dictionary] = []
	for code: String in DEFAULT_WATCH_SYMBOLS:
		defaults.append(catalog.search(BROWSER_MARKET, code).front())
	var watch_error := watch_list.seed_defaults(defaults)
	if watch_error != OK:
		_set_status("关注列表读取或初始化失败（%s）" % error_string(watch_error))


func _process(delta: float) -> void:
	_elapsed += delta
	if _elapsed < 0.25:
		return
	_elapsed = 0.0
	var gate: bool = true
	var hint := ""
	if mode == "live":
		gate = false
		hint = "等待实时成交"
		var live_trade_ready: bool = _has_live_okx_trades() if _live_only \
			else (is_instance_valid(source) and source.get("is_streaming") == true)
		if WatchMonitor.quotes_only(selected_instrument):
			hint = "该品种尚无已验证的方向预测"
		elif _showing_http_sample():
			hint = "HTTPS 采样期间暂停预测"
		elif live_trade_ready:
			var last: Dictionary = model.latest_trade()
			if not last.is_empty():
				var age_ms: float = Time.get_unix_time_from_system() * 1000.0 - int(last.ts)
				var max_age: int = MarketModel.forecast_max_age(chart.forecast_instrument, chart.forecast_seconds, int(last.ts))
				gate = age_ms >= -10_000 and age_ms <= max_age
				if age_ms > max_age:
					hint = "近期无实时成交"
		if _is_trading_pilot_selected():
			gate = false
			hint = _pilot_chart_hint()
	if chart.allow_forecast != gate or chart.unavailable_message != hint:
		chart.allow_forecast = gate
		chart.unavailable_message = hint
		_dirty = true
	_update_badge()
	if _is_trading_pilot_selected():
		_update_trading_pilot()
	if _dirty:
		_dirty = false
		chart.refresh()


func _make_theme() -> void:
	chinese = SystemFont.new()
	chinese.font_names = PackedStringArray(["Noto Sans CJK SC", "Microsoft YaHei", "PingFang SC", "Noto Sans SC", "Droid Sans Fallback"])
	mono = SystemFont.new()
	mono.font_names = PackedStringArray(["DejaVu Sans Mono", "Consolas", "Menlo", "Droid Sans Mono", "Noto Sans Mono"])
	var global_theme := Theme.new()
	global_theme.default_font = chinese
	global_theme.default_font_size = 20 if _portrait_ui else 14
	global_theme.set_color("font_color", "Label", TEXT)
	theme = global_theme


func _make_ui() -> void:
	_compact_ui = _portrait_ui or get_viewport_rect().size.y < TapeChart.COMPACT_VIEWPORT_HEIGHT
	if _live_only:
		_make_mobile_ui()
		return
	var background := ColorRect.new()
	background.color = BG
	background.mouse_filter = Control.MOUSE_FILTER_IGNORE
	background.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	add_child(background)

	var outer := MarginContainer.new()
	outer.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	var side_margin := 20 if _portrait_ui else (18 if _compact_ui else 28)
	outer.add_theme_constant_override("margin_left", side_margin)
	outer.add_theme_constant_override("margin_top", 14 if _portrait_ui else (9 if _compact_ui else 21))
	outer.add_theme_constant_override("margin_right", side_margin)
	outer.add_theme_constant_override("margin_bottom", 12 if _portrait_ui else (8 if _compact_ui else 17))
	add_child(outer)
	var stack := VBoxContainer.new()
	stack.add_theme_constant_override("separation", 9 if _portrait_ui else (6 if _compact_ui else 12))
	outer.add_child(stack)

	var header_area := Control.new()
	header_area.custom_minimum_size.y = 64 if _portrait_ui else (44 if _compact_ui else 48)
	stack.add_child(header_area)
	var header := HBoxContainer.new()
	header.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	header.add_theme_constant_override("separation", 8 if _compact_ui else 12)
	header_area.add_child(header)
	header.add_child(_app_mark())
	var title := _label("成交脉冲图", 24 if _compact_ui else 28, INK)
	if _portrait_ui:
		var identity := VBoxContainer.new()
		identity.add_theme_constant_override("separation", 0)
		identity.size_flags_vertical = Control.SIZE_SHRINK_CENTER
		header.add_child(identity)
		title.add_theme_font_size_override("font_size", 29)
		identity.add_child(title)
		identity.add_child(_label("虚拟币 · OKX", 10, MUTED))
	else:
		header.add_child(title)
	_spacer(header)
	mode_label = _label("○  等待连接" if _live_only else "模拟", 13, AMBER)
	if _live_only:
		var live_badge := PanelContainer.new()
		live_badge.custom_minimum_size = Vector2(152, 43)
		live_badge.size_flags_vertical = Control.SIZE_SHRINK_CENTER
		live_badge.add_theme_stylebox_override("panel", _box(Color("#11232b"), Color("#29434b"), 18, 1, 12))
		mode_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
		live_badge.add_child(mode_label)
		header.add_child(live_badge)
	else:
		if not _portrait_ui:
			header.add_child(mode_label)
			header.add_child(_separator(true, 5))
		_make_source_modes(header)
	if not _portrait_ui:
		_make_market_label(header_area)
	_make_market_browser(stack)

	var metrics := PanelContainer.new()
	metrics.add_theme_stylebox_override("panel", _box(PANEL, EDGE, 8, 1))
	stack.add_child(metrics)
	var metric_stack := VBoxContainer.new()
	metric_stack.add_theme_constant_override("separation", 0)
	metrics.add_child(metric_stack)
	var metric_row := HBoxContainer.new()
	metric_row.add_theme_constant_override("separation", 0)
	metric_stack.add_child(metric_row)
	var metric_gap := 6 if _compact_ui else 13
	var section: VBoxContainer = _metric(metric_row, "最新成交", 1.06)
	last_price_value = _metric_value(section, 28, INK)
	last_price_detail = _metric_detail(section)
	metric_row.add_child(_separator(true, metric_gap))
	section = _metric(metric_row, "近 15 分钟走势" if _live_only else "近 15 分钟已实现趋势", 1.13)
	trend_value = _metric_value(section, 23, INK)
	trend_value.add_theme_font_override("font", chinese)
	trend_detail = _metric_detail(section)
	trend_detail.mouse_filter = Control.MOUSE_FILTER_PASS
	metric_row.add_child(_separator(true, metric_gap))
	section = _metric(metric_row, "主动净量", 1.0)
	pressure_value = _metric_value(section, 24, BUY)
	pressure_detail = _metric_detail(section)
	pressure_detail.mouse_filter = Control.MOUSE_FILTER_PASS
	if _portrait_ui:
		metric_stack.add_child(_separator())
		metric_row = HBoxContainer.new()
		metric_row.add_theme_constant_override("separation", 0)
		metric_stack.add_child(metric_row)
	else:
		metric_row.add_child(_separator(true, metric_gap))
	section = _metric(metric_row, "窗口成交", 0.98)
	volume_value = _metric_value(section, 24, INK)
	volume_detail = _metric_detail(section)
	volume_detail.mouse_filter = Control.MOUSE_FILTER_PASS
	metric_row.add_child(_separator(true, metric_gap))
	section = _metric(metric_row, "买一 / 卖一", 1.4 if _portrait_ui else 1.0)
	quote_value = _metric_value(section, 19, INK)
	quote_detail = _metric_detail(section)
	quote_value.mouse_filter = Control.MOUSE_FILTER_PASS
	quote_detail.mouse_filter = Control.MOUSE_FILTER_PASS

	var chart_box := PanelContainer.new()
	chart_box.size_flags_vertical = Control.SIZE_EXPAND_FILL
	chart_box.add_theme_stylebox_override("panel", _box(PANEL, EDGE, 8, 1))
	stack.add_child(chart_box)
	var chart_stack := VBoxContainer.new()
	chart_stack.add_theme_constant_override("separation", 0)
	chart_box.add_child(chart_stack)

	var controls_pad := _margin(12, 3, 12, 3) if _compact_ui else _margin(18, 11, 18, 11)
	chart_stack.add_child(controls_pad)
	var control_stack := VBoxContainer.new()
	control_stack.add_theme_constant_override("separation", 5)
	controls_pad.add_child(control_stack)
	var controls := HBoxContainer.new()
	controls.add_theme_constant_override("separation", 5 if _compact_ui else 7)
	control_stack.add_child(controls)
	var chart_control_height := 56 if _portrait_ui else (40 if _compact_ui else 31)
	var subject: Control = controls
	if _portrait_ui:
		var identity := VBoxContainer.new()
		identity.add_theme_constant_override("separation", 0)
		identity.size_flags_vertical = Control.SIZE_SHRINK_CENTER
		controls.add_child(identity)
		subject = identity
	section_symbol = _label(DEFAULT_SYMBOL if _live_only else "DEMO", 19, INK)
	section_symbol.add_theme_font_override("font", mono)
	section_symbol.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	section_symbol.custom_minimum_size.x = 120
	section_symbol.mouse_filter = Control.MOUSE_FILTER_PASS
	subject.add_child(section_symbol)
	_section_star = _button("☆", 60 if _portrait_ui else (42 if _compact_ui else 32), chart_control_height)
	_section_star.pressed.connect(func() -> void: _toggle_watch(_viewed_instrument()))
	controls.add_child(_section_star)
	section_name = _label("", 13, MUTED)
	section_name.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	section_name.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	section_name.mouse_filter = Control.MOUSE_FILTER_PASS
	subject.add_child(section_name)
	_cross_market_label = _label("", 12, MUTED)
	_cross_market_label.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	_cross_market_label.custom_minimum_size.x = 125
	_cross_market_label.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_cross_market_label.size_flags_stretch_ratio = 2.0
	_cross_market_label.mouse_filter = Control.MOUSE_FILTER_PASS
	_cross_market_label.hide()
	if _portrait_ui:
		_spacer(controls)
	controls.add_child(_cross_market_label)
	connect_button = _button("连接", 94 if _portrait_ui else (58 if _compact_ui else 53), chart_control_height)
	connect_button.pressed.connect(_connect_button_pressed)
	controls.add_child(connect_button)
	if _portrait_ui:
		controls = HBoxContainer.new()
		controls.add_theme_constant_override("separation", 6)
		control_stack.add_child(controls)
	var view_group := ButtonGroup.new()
	for period: Array in [["5 分钟", 300_000], ["30 分钟", 1_800_000], ["2 小时", 7_200_000], ["全部", 0]]:
		var view := _button(period[0], 83 if _portrait_ui else (65 if _compact_ui else 60), chart_control_height)
		if _portrait_ui:
			view.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		view.toggle_mode = true
		view.button_group = view_group
		view.pressed.connect(_select_window.bind(period[1]))
		_view_buttons[period[1]] = view
		controls.add_child(view)
	controls.add_child(_separator(true, 6))
	var projection := OptionButton.new()
	_projection_selector = projection
	projection.tooltip_text = "未来情景时长"
	for mins: int in [1, 5, 10, 15]:
		projection.add_item("未来 %d 分钟" % mins, mins)
	_style_button(projection, 156 if _portrait_ui else 119, chart_control_height)
	if _portrait_ui:
		projection.get_popup().add_theme_constant_override("v_separation", 16)
	projection.select(1)
	projection.item_selected.connect(_select_horizon.bind(projection))
	controls.add_child(projection)
	_make_pilot_horizon_selector(controls, chart_control_height)
	follow_button = _button("跟随最新", 111 if _portrait_ui else 84, chart_control_height)
	follow_button.pressed.connect(_jump_to_latest)
	controls.add_child(follow_button)

	chart_stack.add_child(_separator())
	_make_pilot_bar(chart_stack)
	chart = TapeChart.new()
	chart.model = model
	chart.typeface = chinese
	chart.mono = mono
	chart.view_changed.connect(_paint_summary)
	chart_stack.add_child(chart)
	chart_stack.add_child(_separator())

	var legend_pad := _margin(12, 3, 12, 3) if _compact_ui else _margin(18, 10, 18, 10)
	chart_stack.add_child(legend_pad)
	var legend_stack := VBoxContainer.new()
	legend_stack.add_theme_constant_override("separation", 4)
	legend_pad.add_child(legend_stack)
	var legend := HBoxContainer.new()
	legend.add_theme_constant_override("separation", 11 if _compact_ui else 18)
	legend_stack.add_child(legend)
	if _portrait_ui:
		legend.alignment = BoxContainer.ALIGNMENT_CENTER
	_legend_item(legend, BUY, "主动买")
	_legend_item(legend, SELL, "主动卖")
	_legend_item(legend, Color("#919eaf"), "方向未知")
	_legend_item(legend, Color("#738991"), "历史趋势", true)
	_legend_item(legend, TapeChart.FORECAST_UP, "未来上涨")
	_legend_item(legend, TapeChart.FORECAST_DOWN, "未来下跌")
	var touch := _portrait_ui or OS.has_feature("android")
	var gestures := "双指缩放  ·  拖动查看历史  ·  点按查价" if touch else "滚轮缩放  ·  拖动查看历史  ·  悬停查价"
	var gesture_hint := _label(gestures, 12, MUTED)
	if _portrait_ui:
		gesture_hint.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
		legend_stack.add_child(gesture_hint)
	else:
		_spacer(legend)
		legend.add_child(gesture_hint)

	var footer: BoxContainer = VBoxContainer.new() if _portrait_ui else HBoxContainer.new()
	footer.add_theme_constant_override("separation", 2 if _portrait_ui else 18)
	stack.add_child(footer)
	var status_row := footer
	if _portrait_ui:
		status_row = HBoxContainer.new()
		status_row.add_theme_constant_override("separation", 8)
		footer.add_child(status_row)
	status_label = _label("", 12, TEXT)
	status_label.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	status_label.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	status_label.mouse_filter = Control.MOUSE_FILTER_PASS
	status_row.add_child(status_label)
	if _portrait_ui and not _live_only:
		status_row.add_child(mode_label)
	coverage_label = _label("", 12, MUTED)
	if _portrait_ui:
		coverage_label.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	else:
		coverage_label.horizontal_alignment = HORIZONTAL_ALIGNMENT_RIGHT
	footer.add_child(coverage_label)

	if not _live_only:
		open_file = FileDialog.new()
		open_file.title = "打开逐笔成交 CSV"
		open_file.access = FileDialog.ACCESS_FILESYSTEM
		open_file.file_mode = FileDialog.FILE_MODE_OPEN_FILE
		open_file.add_filter("*.csv", "逐笔成交 CSV")
		open_file.file_selected.connect(_start_replay)
		add_child(open_file)
	_make_watch_popup()


func _make_mobile_ui() -> void:
	var background := ColorRect.new()
	background.color = BG
	background.mouse_filter = Control.MOUSE_FILTER_IGNORE
	background.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	add_child(background)

	var outer := _margin(24, 14, 24, 14)
	outer.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	add_child(outer)
	var layout := VBoxContainer.new()
	layout.add_theme_constant_override("separation", 12)
	outer.add_child(layout)

	var header := HBoxContainer.new()
	header.add_theme_constant_override("separation", 10)
	layout.add_child(header)
	header.add_child(_app_mark())
	header.add_child(_label("成交脉冲图", 18, INK))
	_spacer(header)
	mode_label = _label("○  连接中", 12, MUTED)
	header.add_child(mode_label)
	_watch_button = _mobile_button("关注", 132, 78)
	_watch_button.pressed.connect(_open_watch_popup)
	header.add_child(_watch_button)

	_make_market_tabs(layout)
	_make_mobile_quick_markets(layout)
	_make_mobile_quote(layout)
	_make_mobile_chart(layout)
	_make_mobile_picker()
	_make_mobile_details()
	_make_mobile_network()
	_make_watch_popup()


func _make_mobile_quote(parent: Control) -> void:
	var quote_panel := PanelContainer.new()
	quote_panel.add_theme_stylebox_override("panel", _box(PHONE_SURFACE, PHONE_LINE, 19, 1))
	parent.add_child(quote_panel)
	var inset := _margin(20, 14, 20, 15)
	quote_panel.add_child(inset)
	var content := VBoxContainer.new()
	content.add_theme_constant_override("separation", 6)
	inset.add_child(content)

	var instrument := HBoxContainer.new()
	instrument.add_theme_constant_override("separation", 8)
	content.add_child(instrument)
	var identity := VBoxContainer.new()
	identity.add_theme_constant_override("separation", 0)
	identity.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	identity.size_flags_vertical = Control.SIZE_SHRINK_CENTER
	instrument.add_child(identity)
	section_symbol = _label(DEFAULT_SYMBOL, 23, INK)
	section_symbol.add_theme_font_override("font", mono)
	section_symbol.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	identity.add_child(section_symbol)
	section_name = _label("", 13, MUTED)
	section_name.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	identity.add_child(section_name)
	_section_star = _mobile_button("☆", 80, 78)
	_section_star.add_theme_font_size_override("font_size", 30)
	_section_star.pressed.connect(func() -> void: _toggle_watch(_viewed_instrument()))
	instrument.add_child(_section_star)
	var search := _mobile_button("搜品种", 145, 78)
	search.pressed.connect(_open_mobile_picker)
	instrument.add_child(search)

	var prices := HBoxContainer.new()
	prices.add_theme_constant_override("separation", 10)
	content.add_child(prices)
	last_price_value = _label("—", 44, INK)
	last_price_value.add_theme_font_override("font", mono)
	prices.add_child(last_price_value)
	_mobile_price_unit = _label("", 14, MUTED)
	_mobile_price_unit.size_flags_vertical = Control.SIZE_SHRINK_END
	prices.add_child(_mobile_price_unit)
	_spacer(prices)

	var quote_meta := HBoxContainer.new()
	quote_meta.add_theme_constant_override("separation", 12)
	content.add_child(quote_meta)
	last_price_detail = _label("等待成交", 12, MUTED)
	last_price_detail.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	last_price_detail.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	quote_meta.add_child(last_price_detail)
	trend_value = _label("样本不足", 13, TEXT)
	trend_value.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	trend_value.horizontal_alignment = HORIZONTAL_ALIGNMENT_RIGHT
	trend_value.custom_minimum_size.x = 198
	quote_meta.add_child(trend_value)


func _make_mobile_quick_markets(parent: Control) -> void:
	_mobile_quick_row = HBoxContainer.new()
	_mobile_quick_row.add_theme_constant_override("separation", 7)
	parent.add_child(_mobile_quick_row)


func _refresh_mobile_quick_markets() -> void:
	for child: Node in _mobile_quick_row.get_children():
		_mobile_quick_row.remove_child(child)
		child.queue_free()
	_mobile_quick_buttons.clear()
	for item: Dictionary in catalog.popular(_browser_market).slice(0, 4):
		var code: String = item.symbol
		var label := code.get_slice("-", 0)
		if _browser_market == OKX_OPTIONS:
			label = "%s %s %s" % [label, code.get_slice("-", 3), code.get_slice("-", 4)]
		var button := _mobile_button(label, 0, 66)
		button.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		button.toggle_mode = true
		button.clip_text = true
		button.tooltip_text = code
		button.set_pressed_no_signal(code == selected_instrument.get("symbol"))
		if code == selected_instrument.get("symbol"):
			button.add_theme_color_override("font_color", BUY)
		button.pressed.connect(_select_instrument.bind(item))
		_mobile_quick_row.add_child(button)
		_mobile_quick_buttons[code] = button
	_mobile_quick_row.visible = not _mobile_quick_buttons.is_empty()


func _make_mobile_chart(parent: Control) -> void:
	_mobile_chart_panel = PanelContainer.new()
	_mobile_chart_panel.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_mobile_chart_panel.add_theme_stylebox_override("panel", _box(PHONE_SURFACE, PHONE_LINE, 19, 1))
	parent.add_child(_mobile_chart_panel)
	var stack := VBoxContainer.new()
	stack.add_theme_constant_override("separation", 0)
	_mobile_chart_panel.add_child(stack)

	var toolbar_inset := _margin(13, 12, 13, 8)
	stack.add_child(toolbar_inset)
	var toolbar := HBoxContainer.new()
	toolbar.add_theme_constant_override("separation", 10)
	toolbar_inset.add_child(toolbar)
	var periods := HBoxContainer.new()
	periods.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	periods.add_theme_constant_override("separation", 4)
	toolbar.add_child(periods)
	var view_group := ButtonGroup.new()
	for period: Array in [["5 分", 300_000], ["30 分", 1_800_000], ["2 小时", 7_200_000], ["全部", 0]]:
		var button := _mobile_button(period[0], 0, 72)
		button.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		button.toggle_mode = true
		button.button_group = view_group
		button.pressed.connect(_select_window.bind(period[1]))
		periods.add_child(button)
		_view_buttons[period[1]] = button
	var projection := OptionButton.new()
	_projection_selector = projection
	for mins: int in [1, 5, 10, 15]:
		projection.add_item("预测 %d 分" % mins, mins)
	_style_mobile_button(projection, 150, 72)
	projection.get_popup().add_theme_constant_override("v_separation", 18)
	projection.select(1)
	projection.item_selected.connect(_select_horizon.bind(projection))
	toolbar.add_child(projection)
	_make_pilot_horizon_selector(toolbar, 72)

	_make_pilot_bar(stack)
	chart = TapeChart.new()
	chart.mobile_presentation = true
	chart.model = model
	chart.typeface = chinese
	chart.mono = mono
	chart.view_changed.connect(_paint_summary)
	stack.add_child(chart)

	var footer_inset := _margin(16, 8, 16, 12)
	stack.add_child(footer_inset)
	var footer := HBoxContainer.new()
	footer.add_theme_constant_override("separation", 8)
	footer_inset.add_child(footer)
	_legend_item(footer, BUY, "主动买")
	_legend_item(footer, SELL, "主动卖")
	_legend_item(footer, Color("#919eaf"), "未知")
	_spacer(footer)
	follow_button = _mobile_button("跟随最新", 128, 76)
	follow_button.pressed.connect(_jump_to_latest)
	footer.add_child(follow_button)
	var details := _mobile_button("行情详情", 134, 76)
	details.pressed.connect(_open_mobile_details)
	footer.add_child(details)


func _make_pilot_horizon_selector(parent: Control, height: int) -> void:
	var selector := OptionButton.new()
	_pilot_horizon_selector = selector
	selector.tooltip_text = "NVDA 方向观察时长"
	selector.add_item("观察 5 分", 300)
	selector.add_item("观察 10 分", 600)
	selector.add_item("纸面 15 分", PILOT_HORIZON_SECONDS)
	if _live_only:
		_style_mobile_button(selector, 150, height)
	elif _portrait_ui:
		_style_button(selector, 156, height)
	else:
		_style_button(selector, 119, height)
	if _portrait_ui:
		selector.get_popup().add_theme_constant_override("v_separation", 18)
	selector.select(0)
	selector.item_selected.connect(_select_pilot_horizon)
	selector.hide()
	parent.add_child(selector)


func _make_pilot_bar(parent: Control) -> void:
	_pilot_bar = _margin(16, 10 if _live_only else 3, 16, 10 if _live_only else 3)
	_pilot_bar.mouse_filter = Control.MOUSE_FILTER_PASS
	_pilot_bar.hide()
	parent.add_child(_pilot_bar)
	var row := HBoxContainer.new()
	row.mouse_filter = Control.MOUSE_FILTER_IGNORE
	row.add_theme_constant_override("separation", 8)
	_pilot_bar.add_child(row)
	_pilot_status = _label("", 14, INK)
	_pilot_status.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_pilot_status.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	row.add_child(_pilot_status)
	_pilot_expiry = _label("", 12, TEXT)
	row.add_child(_pilot_expiry)


func _make_mobile_picker() -> void:
	_mobile_picker = PanelContainer.new()
	_mobile_picker.add_theme_stylebox_override("panel", _box(BG, BG, 0))
	_mobile_picker.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	_mobile_picker.z_index = 10
	_mobile_picker.hide()
	add_child(_mobile_picker)
	var inset := _margin(24, 14, 24, 16)
	_mobile_picker.add_child(inset)
	var layout := VBoxContainer.new()
	layout.add_theme_constant_override("separation", 14)
	inset.add_child(layout)
	var heading := HBoxContainer.new()
	heading.add_theme_constant_override("separation", 12)
	layout.add_child(heading)
	var back := _mobile_button("‹ 返回", 108, 80)
	back.pressed.connect(_close_mobile_picker)
	heading.add_child(back)
	heading.add_child(_label("选择品种", 23, INK))
	_spacer(heading)
	heading.add_child(_label("OKX", 12, MUTED))

	var search_row := HBoxContainer.new()
	search_row.add_theme_constant_override("separation", 8)
	layout.add_child(search_row)
	search_input = LineEdit.new()
	search_input.max_length = 48
	search_input.placeholder_text = MARKET_SEARCH[BROWSER_MARKET]
	search_input.custom_minimum_size.y = 84
	search_input.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	search_input.clear_button_enabled = true
	search_input.add_theme_font_size_override("font_size", 24)
	search_input.add_theme_color_override("font_color", INK)
	search_input.add_theme_color_override("font_placeholder_color", MUTED)
	search_input.add_theme_stylebox_override("normal", _box(PHONE_SURFACE, PHONE_LINE, 13, 1, 15))
	search_input.add_theme_stylebox_override("focus", _box(Color.TRANSPARENT, BUY, 13, 2))
	search_input.text_changed.connect(_refresh_market_browser)
	search_input.text_submitted.connect(_submit_instrument_search)
	search_row.add_child(search_input)
	var submit := _mobile_button("查找", 104, 84)
	submit.pressed.connect(func() -> void: _submit_instrument_search(search_input.text))
	search_row.add_child(submit)
	market_heading = _label("热门交易对", 14, TEXT)
	layout.add_child(market_heading)
	var scroller := ScrollContainer.new()
	scroller.horizontal_scroll_mode = ScrollContainer.SCROLL_MODE_DISABLED
	scroller.size_flags_vertical = Control.SIZE_EXPAND_FILL
	layout.add_child(scroller)
	market_cards = VBoxContainer.new()
	market_cards.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	market_cards.add_theme_constant_override("separation", 7)
	scroller.add_child(market_cards)


func _make_mobile_details() -> void:
	_mobile_details = Control.new()
	_mobile_details.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	_mobile_details.z_index = 10
	_mobile_details.hide()
	add_child(_mobile_details)
	var scrim := ColorRect.new()
	scrim.color = Color(0.008, 0.02, 0.035, 0.68)
	scrim.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	scrim.gui_input.connect(func(event: InputEvent) -> void:
		if event is InputEventMouseButton and event.button_index == MOUSE_BUTTON_LEFT and event.pressed:
			_close_mobile_details())
	_mobile_details.add_child(scrim)
	var inset := _margin(16, 16, 16, 16)
	inset.mouse_filter = Control.MOUSE_FILTER_IGNORE
	inset.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	_mobile_details.add_child(inset)
	var dock := VBoxContainer.new()
	dock.mouse_filter = Control.MOUSE_FILTER_IGNORE
	dock.alignment = BoxContainer.ALIGNMENT_END
	inset.add_child(dock)
	var sheet := PanelContainer.new()
	sheet.add_theme_stylebox_override("panel", _box(PHONE_SURFACE, PHONE_LINE, 22, 1))
	dock.add_child(sheet)
	var padding := _margin(20, 15, 20, 18)
	sheet.add_child(padding)
	var content := VBoxContainer.new()
	content.add_theme_constant_override("separation", 14)
	padding.add_child(content)
	var heading := HBoxContainer.new()
	content.add_child(heading)
	heading.add_child(_label("行情详情", 21, INK))
	_spacer(heading)
	var close := _mobile_button("关闭", 106, 78)
	close.pressed.connect(_close_mobile_details)
	heading.add_child(close)

	var quote := _mobile_detail_section(content, "买一 / 卖一")
	quote_value = _metric_value(quote, 28, INK)
	quote_detail = _mobile_detail_text(quote)
	var row := HBoxContainer.new()
	row.add_theme_constant_override("separation", 9)
	content.add_child(row)
	var pressure := _mobile_detail_section(row, "主动净量")
	pressure_value = _metric_value(pressure, 25, BUY)
	pressure_detail = _mobile_detail_text(pressure)
	var volume := _mobile_detail_section(row, "窗口成交")
	volume_value = _metric_value(volume, 25, INK)
	volume_detail = _mobile_detail_text(volume)
	var context := _mobile_detail_section(content, "行情状态")
	trend_detail = _mobile_detail_text(context)
	_cross_market_label = _mobile_detail_text(context)
	status_label = _mobile_detail_text(context)
	coverage_label = _mobile_detail_text(context)
	_pilot_details = _label("", 13, BLUE)
	_pilot_details.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	_pilot_details.hide()
	context.add_child(_pilot_details)
	var actions := HBoxContainer.new()
	actions.add_theme_constant_override("separation", 8)
	content.add_child(actions)
	_spacer(actions)
	var network := _mobile_button("网络设置", 145, 78)
	network.pressed.connect(_open_mobile_network)
	actions.add_child(network)
	connect_button = _mobile_button("连接", 108, 78)
	connect_button.pressed.connect(_connect_button_pressed)
	actions.add_child(connect_button)


func _make_mobile_network() -> void:
	_mobile_network = PanelContainer.new()
	_mobile_network.add_theme_stylebox_override("panel", _box(BG, BG, 0))
	_mobile_network.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	_mobile_network.z_index = 11
	_mobile_network.hide()
	add_child(_mobile_network)
	var inset := _margin(24, 14, 24, 20)
	_mobile_network.add_child(inset)
	var layout := VBoxContainer.new()
	layout.add_theme_constant_override("separation", 16)
	inset.add_child(layout)
	var header := HBoxContainer.new()
	header.add_theme_constant_override("separation", 12)
	layout.add_child(header)
	var back := _mobile_button("‹ 返回", 110, 78)
	back.pressed.connect(_close_mobile_network)
	header.add_child(back)
	var title := _label("网络设置", 23, INK)
	title.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	header.add_child(title)
	var check := _mobile_button("重新检测", 150, 78)
	check.pressed.connect(_recheck_mobile_network)
	header.add_child(check)

	var scroll := ScrollContainer.new()
	scroll.horizontal_scroll_mode = ScrollContainer.SCROLL_MODE_DISABLED
	scroll.size_flags_vertical = Control.SIZE_EXPAND_FILL
	layout.add_child(scroll)
	var form := VBoxContainer.new()
	form.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	form.add_theme_constant_override("separation", 16)
	scroll.add_child(form)
	var connection := _mobile_detail_section(form, "行情连接")
	_network_ws_label = _network_description(connection, "正在检测连接", TEXT)
	_network_probe_label = _network_description(connection, "HTTPS 连通性 · 待检测", MUTED)
	_network_http_label = _network_description(connection, "", MUTED)

	var relay := _mobile_detail_section(form, "HTTPS 行情中转（可选）")
	_network_description(relay, "留空时直连 OKX。填写兼容 OKX 公开行情接口的中转地址后，保存并重新连接。", TEXT)
	_network_relay = LineEdit.new()
	_network_relay.placeholder_text = "https://relay.example.com"
	_network_relay.max_length = 280
	_network_relay.virtual_keyboard_type = LineEdit.KEYBOARD_TYPE_URL
	_network_relay.clear_button_enabled = true
	_network_relay.custom_minimum_size.y = 84
	_network_relay.add_theme_font_size_override("font_size", 23)
	_network_relay.add_theme_color_override("font_color", INK)
	_network_relay.add_theme_color_override("font_placeholder_color", MUTED)
	_network_relay.add_theme_stylebox_override("normal", _box(PHONE_SURFACE, PHONE_LINE, 12, 1, 14))
	_network_relay.add_theme_stylebox_override("focus", _box(Color.TRANSPARENT, BUY, 12, 2))
	relay.add_child(_network_relay)
	_network_feedback = _network_description(form, "", MUTED)
	_network_feedback.hide()
	var save := _mobile_button("保存并重连", 166, 84)
	save.pressed.connect(_save_mobile_network)
	form.add_child(save)


func _network_description(parent: Control, message: String, color: Color) -> Label:
	var label := _label(message, 14, color)
	label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	parent.add_child(label)
	return label


func _mobile_detail_section(parent: Control, title: String) -> VBoxContainer:
	var plate := PanelContainer.new()
	plate.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	plate.add_theme_stylebox_override("panel", _box(PHONE_CONTROL, PHONE_CONTROL, 12))
	parent.add_child(plate)
	var inset := _margin(14, 10, 14, 11)
	plate.add_child(inset)
	var labels := VBoxContainer.new()
	labels.add_theme_constant_override("separation", 3)
	inset.add_child(labels)
	labels.add_child(_label(title, 12, TEXT))
	return labels


func _mobile_detail_text(parent: Control) -> Label:
	var label := _label("等待数据", 12, MUTED)
	label.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	parent.add_child(label)
	return label


func _mobile_button(title: String, width: int, height: int) -> Button:
	var button := Button.new()
	button.text = title
	_style_mobile_button(button, width, height)
	return button


func _style_mobile_button(button: Button, width: int, height: int) -> void:
	_style_button(button, width, height)
	button.add_theme_color_override("font_color", INK)
	button.add_theme_color_override("font_disabled_color", MUTED)
	button.add_theme_stylebox_override("normal", _box(PHONE_CONTROL, PHONE_CONTROL, 12, 1, 10))
	button.add_theme_stylebox_override("hover", _box(Color("#203541"), PHONE_LINE, 12, 1, 10))
	button.add_theme_stylebox_override("pressed", _box(Color("#1b3e3c"), Color("#38625c"), 12, 1, 10))
	button.add_theme_stylebox_override("disabled", _box(PHONE_SURFACE, PHONE_SURFACE, 12, 0, 10))
	button.add_theme_stylebox_override("focus", _box(Color.TRANSPARENT, Color("#629b9a"), 12, 1))


func _open_mobile_picker() -> void:
	_close_mobile_details()
	_refresh_market_browser()
	_mobile_picker.show()


func _close_mobile_picker() -> void:
	search_input.release_focus()
	_mobile_picker.hide()


func _open_mobile_details() -> void:
	_close_mobile_picker()
	_mobile_details.show()


func _close_mobile_details() -> void:
	_mobile_details.hide()


func _open_mobile_network() -> void:
	_close_mobile_details()
	_network_relay.text = str(_network_settings.get("relay_url", ""))
	_network_feedback.hide()
	if not _network_settings.get("ok", true):
		_show_network_feedback(str(_network_settings.get("message", "")), SELL)
	_update_network_status()
	_mobile_network.show()
	if not is_instance_valid(_network_probe):
		_probe_mobile_https()


func _close_mobile_network() -> void:
	_network_relay.release_focus()
	_mobile_network.hide()
	_open_mobile_details()


func _save_mobile_network() -> void:
	var checked := OKXNetworkSettings.validate_relay(_network_relay.text)
	if not checked.get("ok", false):
		_show_network_feedback(str(checked.get("message", "中转地址无效。")), SELL)
		return
	var relay_url: String = checked.relay_url
	var error := OKXNetworkSettings.save_settings(relay_url)
	if error != OK:
		_show_network_feedback("保存网络设置失败（%s）。" % error_string(error), SELL)
		return
	_network_relay.release_focus()
	_network_relay.text = relay_url
	_network_settings = checked
	_recheck_mobile_network(true)


func _recheck_mobile_network(saved: bool = false) -> void:
	_close_source()
	if saved:
		_reset_market_catalog()
		watch_monitor.set_okx_endpoints(OKXNetworkSettings.endpoints(_network_settings))
		_show_network_feedback("网络设置已保存。", TEXT)
	else:
		_network_feedback.hide()
	_request_market_catalog(_browser_market, true)
	if not selected_instrument.is_empty():
		_start_live()
	_probe_mobile_https()


func _show_network_feedback(message: String, color: Color) -> void:
	_network_feedback.text = message
	_network_feedback.add_theme_color_override("font_color", color)
	_network_feedback.show()


func _cancel_mobile_https_probe() -> void:
	if is_instance_valid(_network_probe):
		_network_probe.cancel_request()
		_network_probe.queue_free()
		_network_probe = null
	_network_probe_label.text = "HTTPS 连通性 · 待检测"
	_network_probe_label.add_theme_color_override("font_color", MUTED)


func _probe_mobile_https() -> void:
	_cancel_mobile_https_probe()
	if not is_instance_valid(source):
		_network_probe_label.text = "HTTPS 连通性 · 请重新检测"
		return
	var context: Dictionary = source.public_sampling_context()
	var rest: String = context.get("rest", "")
	if not rest.begins_with("https://"):
		_network_probe_label.text = "HTTPS 连通性 · 行情地址不可用"
		return
	var request := HTTPRequest.new()
	request.use_threads = true
	request.timeout = 6.0
	request.max_redirects = 0
	request.body_size_limit = 4096
	_network_probe = request
	add_child(request)
	_network_probe_label.text = "HTTPS 连通性 · 检测中"
	request.request_completed.connect(_on_mobile_https_probe.bind(request, Time.get_ticks_msec()), CONNECT_ONE_SHOT)
	var error := request.request(rest + "/api/v5/public/time", ["Accept: application/json", "Cache-Control: no-cache"])
	if error != OK:
		_cancel_mobile_https_probe()
		_report_https_probe("发送失败（%s）" % error_string(error), SELL)


func _on_mobile_https_probe(result: int, status: int, _headers: PackedStringArray, body: PackedByteArray,
		request: HTTPRequest, started: int) -> void:
	if request != _network_probe:
		return
	_network_probe = null
	request.queue_free()
	if result != HTTPRequest.RESULT_SUCCESS or status != 200:
		_report_https_probe(OKXHTTPFallback._request_error(result, status), SELL)
		return
	var timestamp := _okx_probe_time(body)
	if timestamp == 0:
		_report_https_probe("未收到有效的 OKX 时间响应", SELL)
		return
	_report_https_probe("已连通（%d 毫秒） · OKX 时间 %s UTC" % [
		Time.get_ticks_msec() - started, TapeChart.time_text(timestamp, true, true)], BUY)


func _report_https_probe(message: String, color: Color) -> void:
	_network_probe_label.text = "HTTPS 最近检测 · " + message
	_network_probe_label.add_theme_color_override("font_color", color)


static func _okx_probe_time(body: PackedByteArray) -> int:
	var payload: Variant = JSON.parse_string(body.get_string_from_utf8())
	if not payload is Dictionary or str(payload.get("code")) != "0":
		return 0
	var records: Variant = payload.get("data")
	if not records is Array or records.is_empty() or not records[0] is Dictionary:
		return 0
	var value := str(records[0].get("ts", ""))
	if not value.is_valid_int():
		return 0
	var timestamp := value.to_int()
	return timestamp if timestamp > 0 and timestamp <= 253_402_300_799_999 else 0


func _make_source_modes(parent: Control) -> void:
	var modes := HBoxContainer.new()
	modes.add_theme_constant_override("separation", 3)
	parent.add_child(modes)
	var mode_group := ButtonGroup.new()
	var mode_width := 99 if _portrait_ui else (64 if _compact_ui else 58)
	var mode_height := 64 if _portrait_ui else (42 if _compact_ui else 33)
	for key: String in MODES:
		var button := _button(MODES[key], mode_width, mode_height)
		button.toggle_mode = true
		button.button_group = mode_group
		button.pressed.connect(_apply_mode.bind(key))
		_source_buttons[key] = button
		modes.add_child(button)


func _make_market_label(parent: Control) -> void:
	var shell := PanelContainer.new()
	parent.add_child(shell)
	shell.set_anchors_preset(Control.PRESET_CENTER)
	shell.offset_left = -69
	shell.offset_right = 69
	shell.offset_top = -17
	shell.offset_bottom = 17
	shell.mouse_filter = Control.MOUSE_FILTER_IGNORE
	shell.add_theme_stylebox_override("panel", _box(Color("#0c171f"), EDGE, 9, 1))
	var label := _label("虚拟币 · OKX", 14, TEXT)
	label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	shell.add_child(label)


func _make_market_browser(parent: Control) -> void:
	var panel := PanelContainer.new()
	panel.add_theme_stylebox_override("panel", _box(PANEL, EDGE, 8, 1))
	parent.add_child(panel)
	var pad := _margin(10, 5, 10, 5) if _compact_ui else _margin(14, 10, 14, 12)
	panel.add_child(pad)
	var grid := VBoxContainer.new()
	grid.add_theme_constant_override("separation", 5 if _compact_ui else 9)
	pad.add_child(grid)
	_make_market_tabs(grid)
	var tools := HBoxContainer.new()
	tools.add_theme_constant_override("separation", 7)
	grid.add_child(tools)
	market_heading = _label("热门币种" if _live_only else "热门虚拟币", 15, INK)
	market_heading.custom_minimum_size.x = 85 if _live_only else (116 if _portrait_ui else 100)
	tools.add_child(market_heading)
	var tool_height := 62 if _portrait_ui else (40 if _compact_ui else 32)
	if not _portrait_ui and not _live_only:
		_make_replay_controls(tools, tool_height)
		_spacer(tools)
	_watch_button = _button("☆ 关注", 121 if _portrait_ui else 84, tool_height)
	_watch_button.tooltip_text = "打开后台关注和方向提醒"
	_watch_button.pressed.connect(_open_watch_popup)
	if not _live_only:
		tools.add_child(_watch_button)
	search_input = LineEdit.new()
	search_input.max_length = 48
	search_input.placeholder_text = "搜索币种或交易对"
	var search_width := 170 if _portrait_ui else (265 if _compact_ui else 290)
	search_input.custom_minimum_size = Vector2(search_width, tool_height)
	if _portrait_ui:
		search_input.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	search_input.clear_button_enabled = true
	search_input.add_theme_font_size_override("font_size", 20 if _portrait_ui else 13)
	search_input.add_theme_color_override("font_color", INK)
	search_input.add_theme_color_override("font_placeholder_color", MUTED)
	search_input.add_theme_stylebox_override("normal", _box(Color("#121f2b"), EDGE, 5, 1, 11))
	search_input.add_theme_stylebox_override("focus", _box(Color.TRANSPARENT, Color("#4d7892"), 5, 1))
	search_input.text_changed.connect(_refresh_market_browser)
	search_input.text_submitted.connect(_submit_instrument_search)
	tools.add_child(search_input)
	var search := _button("查找", 74 if _portrait_ui else (60 if _compact_ui else 56), tool_height)
	search.pressed.connect(func() -> void: _submit_instrument_search(search_input.text))
	tools.add_child(search)
	if _live_only:
		tools.add_child(_watch_button)
	if _portrait_ui:
		if not _live_only:
			_make_replay_controls(grid, tool_height)
		var tiled_cards := GridContainer.new()
		tiled_cards.columns = 3
		tiled_cards.add_theme_constant_override("h_separation", 7)
		tiled_cards.add_theme_constant_override("v_separation", 6)
		market_cards = tiled_cards
		market_cards.custom_minimum_size.y = PORTRAIT_CARD_HEIGHT
	else:
		market_cards = HBoxContainer.new()
		market_cards.custom_minimum_size.y = 43 if _compact_ui else 51
		market_cards.add_theme_constant_override("separation", 6 if _compact_ui else 8)
	grid.add_child(market_cards)


func _make_replay_controls(parent: Control, height: int) -> void:
	replay_controls = HBoxContainer.new()
	replay_controls.add_theme_constant_override("separation", 6)
	parent.add_child(replay_controls)
	var pick := _button("打开 CSV", 136 if _portrait_ui else 76, height)
	pick.pressed.connect(_open_replay_dialog)
	replay_controls.add_child(pick)
	pause_button = _button("暂停", 102 if _portrait_ui else 55, height)
	pause_button.pressed.connect(_toggle_replay)
	replay_controls.add_child(pause_button)
	replay_speed = OptionButton.new()
	for speed: int in [1, 10, 60, 300, 1000]:
		replay_speed.add_item("%d×" % speed, speed)
	_style_button(replay_speed, 104 if _portrait_ui else 67, height)
	if _portrait_ui:
		replay_speed.get_popup().add_theme_constant_override("v_separation", 16)
	replay_speed.select(2)
	replay_speed.item_selected.connect(_set_replay_speed)
	replay_controls.add_child(replay_speed)


func _make_market_tabs(parent: Control) -> void:
	var tabs := HBoxContainer.new()
	tabs.add_theme_constant_override("separation", 6)
	tabs.alignment = BoxContainer.ALIGNMENT_CENTER
	parent.add_child(tabs)
	for market: String in MARKET_LABELS:
		var title: String = MARKET_LABELS[market]
		var button := _mobile_button(title, 0, 65) if _live_only else _button(title, 108, 36)
		if _live_only:
			button.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		button.toggle_mode = true
		button.pressed.connect(_change_market.bind(market))
		tabs.add_child(button)
		_market_buttons[market] = button


func _change_market(market: String) -> void:
	var changed := market != _browser_market
	_browser_market = market
	_request_market_catalog(market)
	if not changed:
		_refresh_market_browser()
		return
	search_input.text = ""
	var chosen: Dictionary = _last_selection.get(market, {})
	var candidates := catalog.popular(market)
	if chosen.is_empty() and not candidates.is_empty():
		chosen = candidates.front()
	if not chosen.is_empty():
		_select_instrument(chosen)
		return
	_pending_market_selection = market
	selected_instrument = {}
	_apply_mode("live", false)
	_set_status(_catalog_empty_message(""))


func _catalog_descriptors(market: String) -> Array[Dictionary]:
	var rest: String = OKXNetworkSettings.endpoints(_network_settings).get("rest", "")
	return InstrumentCatalog.instruments_requests(market, rest)


func _reset_market_catalog() -> void:
	for request: HTTPRequest in _catalog_requests.values():
		request.cancel_request()
		request.queue_free()
	_catalog_requests.clear()
	_catalog_states.clear()
	catalog = InstrumentCatalog.new()


func _request_crypto_catalog() -> void:
	_crypto_catalog_requested = true
	_request_market_catalog(BROWSER_MARKET)


func _request_market_catalog(market: String, force: bool = false) -> void:
	for descriptor: Dictionary in _catalog_descriptors(market):
		var url: String = descriptor.url
		if not force and _catalog_states.get(url, "") in ["loading", "loaded"]:
			continue
		var previous: HTTPRequest = _catalog_requests.get(url)
		if is_instance_valid(previous):
			previous.cancel_request()
			previous.queue_free()
		var request := HTTPRequest.new()
		request.use_threads = true
		request.timeout = 10.0
		request.max_redirects = 0
		request.body_size_limit = 4 * 1024 * 1024
		add_child(request)
		_catalog_states[url] = "loading"
		_catalog_requests[url] = request
		request.request_completed.connect(_on_market_catalog.bind(request, descriptor), CONNECT_ONE_SHOT)
		if request.request(url) != OK:
			_catalog_states[url] = "failed"
			_catalog_requests.erase(url)
			request.queue_free()


func _on_market_catalog(result: int, response: int, _headers: PackedStringArray,
		body: PackedByteArray, request: HTTPRequest, descriptor: Dictionary) -> void:
	request.queue_free()
	var url: String = descriptor.url
	if _catalog_requests.get(url) != request:
		return
	_catalog_requests.erase(url)
	var valid := result == HTTPRequest.RESULT_SUCCESS and response == 200 \
		and catalog.set_instruments(JSON.parse_string(body.get_string_from_utf8()), descriptor)
	_catalog_states[url] = "loaded" if valid else "failed"
	if valid and mode == "live" and selected_instrument.get("provider") == "okx":
		var listed := catalog.lookup_okx(symbol)
		if not listed.is_empty() and listed != selected_instrument:
			var previous_market: String = selected_instrument.get("market", BROWSER_MARKET)
			selected_instrument = listed
			_browser_market = listed.market
			if previous_market != _browser_market:
				_last_selection.erase(previous_market)
			_last_selection[_browser_market] = listed.duplicate()
			_set_units()
			section_name.text = _instrument_caption(listed)
			section_name.tooltip_text = section_name.text
			_dirty = true
	if _pending_market_selection == _browser_market and not _pending_market_selection.is_empty():
		var candidates := catalog.popular(_browser_market)
		if not candidates.is_empty() and search_input.text.is_empty():
			_select_instrument(candidates.front())
			return
		_set_status(_catalog_empty_message(""))
	_refresh_market_browser()


func _catalog_empty_message(query: String) -> String:
	var active := false
	var loaded := false
	for descriptor: Dictionary in _catalog_descriptors(_browser_market):
		var state: String = _catalog_states.get(descriptor.url, "")
		active = active or state == "loading"
		loaded = loaded or state == "loaded"
	if active:
		return "正在读取 OKX %s目录…" % MARKET_LABELS[_browser_market]
	if _browser_market != BROWSER_MARKET and not loaded and catalog.popular(_browser_market).is_empty():
		return "当前网络未取得 OKX 品种目录，点当前分类重试。"
	if not query.is_empty():
		return "未找到匹配的 OKX 品种。"
	return "当前 OKX 公开目录暂无可显示品种。"


func _refresh_market_browser(_new_text: String = "") -> void:
	var query: String = search_input.text.strip_edges()
	var result: Array[Dictionary] = catalog.popular(_browser_market) if query.is_empty() \
		else catalog.search(_browser_market, query)
	search_input.placeholder_text = MARKET_SEARCH[_browser_market]
	for market: String in _market_buttons:
		var active: bool = market == _browser_market
		_market_buttons[market].set_pressed_no_signal(active)
		_market_buttons[market].add_theme_color_override("font_color", BUY if active else INK)
	if _live_only:
		_refresh_mobile_markets(query, result)
		return
	market_heading.text = "OKX %s" % MARKET_LABELS[_browser_market] if query.is_empty() else "搜索结果"
	visible_instruments = []
	for child: Node in market_cards.get_children():
		market_cards.remove_child(child)
		child.queue_free()
	var shown := result.slice(0, 6)
	var portrait_columns := clampi(shown.size(), 1, 3)
	if _portrait_ui:
		(market_cards as GridContainer).columns = portrait_columns
	var card_height := int(market_cards.custom_minimum_size.y)
	for item: Dictionary in shown:
		visible_instruments.append(item)
		var name: String = str(item.name)
		var code: String = str(item.symbol)
		var provider: Dictionary = LIVE_PROVIDERS[_provider_index(item.provider)]
		var primary: String = name if not name.is_empty() and name != code else code
		var secondary: String = code if primary != code else _product_label(item)
		if _portrait_ui and primary != code:
			secondary = code
		var card := _button("%s\n%s" % [primary, secondary], 80, card_height)
		card.alignment = HORIZONTAL_ALIGNMENT_LEFT
		card.clip_text = true
		card.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		var viewed: Dictionary = selected_instrument if mode == "live" else _replay_asset
		var selected: bool = viewed.get("symbol") == code and viewed.get("provider") == item.provider
		card.toggle_mode = not _live_only
		if not _live_only:
			card.set_pressed_no_signal(selected)
		card.tooltip_text = "%s · %s" % [code, provider.name]
		card.pressed.connect(_select_instrument.bind(item))
		var tile := HBoxContainer.new()
		tile.add_theme_constant_override("separation", 3)
		tile.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		tile.add_child(card)
		var star := _button("☆", 54 if _portrait_ui else (42 if _compact_ui else 28), card_height)
		_style_watch_star(star, item)
		star.pressed.connect(_toggle_watch.bind(item))
		tile.add_child(star)
		if _live_only:
			card.flat = true
			star.flat = true
			if selected:
				card.add_theme_color_override("font_color", Color("#a3f3db"))
			var surface := PanelContainer.new()
			surface.size_flags_horizontal = Control.SIZE_EXPAND_FILL
			var fill := Color("#193437") if selected else Color("#121f29")
			var border := Color("#3b6664") if selected else EDGE
			surface.add_theme_stylebox_override("panel", _box(fill, border, 8, 1))
			surface.add_child(tile)
			market_cards.add_child(surface)
		else:
			market_cards.add_child(tile)
	if visible_instruments.is_empty():
		market_cards.add_child(_label(_catalog_empty_message(query), 13, MUTED))
	else:
		var slots := ceili(visible_instruments.size() / float(portrait_columns)) * portrait_columns if _portrait_ui else 6
		for index in range(visible_instruments.size(), slots):
			_spacer(market_cards)


func _refresh_mobile_markets(query: String, result: Array[Dictionary]) -> void:
	_refresh_mobile_quick_markets()
	market_heading.text = "OKX %s" % MARKET_LABELS[_browser_market] if query.is_empty() else "搜索结果"
	visible_instruments.assign(result)
	for child: Node in market_cards.get_children():
		market_cards.remove_child(child)
		child.queue_free()
	if visible_instruments.is_empty():
		var empty := _label(_catalog_empty_message(query), 15, MUTED)
		empty.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
		market_cards.add_child(empty)
		return
	for item: Dictionary in visible_instruments:
		var code: String = item.symbol
		var is_selected: bool = code == selected_instrument.get("symbol")
		var row := PanelContainer.new()
		var fill := Color("#183b3b") if is_selected else PHONE_SURFACE
		row.add_theme_stylebox_override("panel", _box(fill, PHONE_LINE, 13, 1))
		market_cards.add_child(row)
		var controls := HBoxContainer.new()
		controls.add_theme_constant_override("separation", 4)
		row.add_child(controls)
		var title: String = str(item.name)
		var label := title + " · " + _product_label(item) if not title.is_empty() and title != code else _product_label(item)
		var open := _mobile_button("%s\n%s" % [label, code], 0, 98)
		open.flat = true
		open.clip_text = true
		open.alignment = HORIZONTAL_ALIGNMENT_LEFT
		open.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		open.pressed.connect(_select_instrument.bind(item))
		controls.add_child(open)
		var watch := _mobile_button("☆", 88, 98)
		watch.flat = true
		watch.add_theme_font_size_override("font_size", 31)
		_style_watch_star(watch, item)
		watch.pressed.connect(_toggle_watch.bind(item))
		controls.add_child(watch)


func _submit_instrument_search(query: String) -> void:
	var clean: String = query.strip_edges()
	if clean.is_empty():
		search_input.grab_focus()
		return
	var matches: Array[Dictionary] = catalog.search(_browser_market, clean)
	if matches.is_empty():
		if _live_only:
			_refresh_mobile_markets(clean, matches)
		_set_status("未找到匹配标的")
		return
	_select_instrument(matches.front())


func _viewed_instrument() -> Dictionary:
	if mode == "live":
		return selected_instrument
	return _replay_asset if mode == "replay" else {}


func _style_watch_star(star: Button, item: Dictionary) -> void:
	var active := watch_list.has(item)
	star.text = "★" if active else "☆"
	star.add_theme_color_override("font_color", AMBER if active else MUTED)
	star.tooltip_text = "取消关注 %s" % item.symbol if active else "后台关注 %s" % item.get("symbol", "")


func _refresh_section_star() -> void:
	var viewed := _viewed_instrument()
	_section_star.visible = viewed.get("provider") == "okx"
	if _section_star.visible:
		_style_watch_star(_section_star, viewed)


func _toggle_watch(instrument: Dictionary) -> void:
	if instrument.get("provider") != "okx":
		return
	var error: Error = watch_list.toggle(instrument)
	if error != OK:
		_set_status("未能保存关注列表（%s）" % error_string(error))


func _make_watch_popup() -> void:
	_watch_popup = PopupPanel.new()
	_watch_popup.theme = theme
	_watch_popup.min_size = Vector2i(380, 340) if _portrait_ui else Vector2i(440, 280)
	if _portrait_ui:
		_watch_popup.wrap_controls = false
	var popup_style := _box(PHONE_SURFACE, PHONE_LINE, 20, 1) if _live_only else _box(PANEL, EDGE, 8, 1)
	if _live_only:
		popup_style.shadow_color = Color(0.0, 0.0, 0.0, 0.55)
		popup_style.shadow_size = 14
	_watch_popup.add_theme_stylebox_override("panel", popup_style)
	add_child(_watch_popup)
	var pad := _margin(16, 14, 16, 14)
	_watch_popup.add_child(pad)
	pad.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	var layout := VBoxContainer.new()
	layout.add_theme_constant_override("separation", 14 if _live_only else 9)
	pad.add_child(layout)
	var heading := HBoxContainer.new()
	layout.add_child(heading)
	heading.add_child(_label("我的关注" if _live_only else "虚拟币关注", 20 if _live_only else 18, INK))
	if _portrait_ui or OS.has_feature("android"):
		_spacer(heading)
	if OS.has_feature("android"):
		var test_button := _mobile_button("测试通知", 145, 79)
		test_button.pressed.connect(_test_android_notification)
		heading.add_child(test_button)
		_notification_test_status = _label("", 13, AMBER)
		_notification_test_status.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
		_notification_test_status.hide()
		layout.add_child(_notification_test_status)
	if _portrait_ui:
		var close := _mobile_button("关闭", 99, 79) if _live_only else _button("关闭", 92, 60)
		close.pressed.connect(_watch_popup.hide)
		heading.add_child(close)
	var watch_note := "前台接收行情，通过多日验证后提醒。" if _live_only else "应用运行时评估。方向至少三天达到 80% 才可能提醒。"
	var description := _label(watch_note, 13, TEXT)
	if _portrait_ui:
		description.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	layout.add_child(description)
	var scroll := ScrollContainer.new()
	scroll.horizontal_scroll_mode = ScrollContainer.SCROLL_MODE_DISABLED
	scroll.custom_minimum_size.y = 180
	scroll.size_flags_vertical = Control.SIZE_EXPAND_FILL
	layout.add_child(scroll)
	_watch_rows = VBoxContainer.new()
	_watch_rows.add_theme_constant_override("separation", 6)
	_watch_rows.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	scroll.add_child(_watch_rows)
	_watch_last_alert = _label("", 12, AMBER)
	_watch_last_alert.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	_watch_last_alert.hide()
	layout.add_child(_watch_last_alert)


func _open_watch_popup() -> void:
	if _live_only:
		_close_mobile_picker()
		_close_mobile_details()
	_refresh_watch_popup()
	_watch_popup.popup_centered(Vector2i(646, 658) if _live_only else (Vector2i(646, 608) if _portrait_ui else Vector2i(494, 336)))


func _test_android_notification() -> void:
	var result := AndroidNotifications.send_test()
	_notification_test_pending = result.get("status") == "permission_pending"
	_show_notification_test_result(str(result.get("message", "无法发送测试通知。")))


func _on_android_notification_permission(permission: String, granted: bool) -> void:
	if not _notification_test_pending or permission != AndroidNotifications.PERMISSION:
		return
	_notification_test_pending = false
	if granted:
		_test_android_notification.call_deferred()
	else:
		_show_notification_test_result("通知权限未开启。可在系统设置中允许后重试。")
		if not _watch_popup.visible:
			_open_watch_popup.call_deferred()


func _show_notification_test_result(message: String) -> void:
	_notification_test_status.text = message
	_notification_test_status.show()
	if not _watch_popup.visible:
		_set_status(message)


func _refresh_watch_popup() -> void:
	_watch_states.clear()
	for child: Node in _watch_rows.get_children():
		_watch_rows.remove_child(child)
		child.queue_free()
	var items := _visible_watches()
	if items.is_empty():
		_watch_rows.add_child(_label("点击标的旁的 ☆ 加入关注。", 13, MUTED))
		return
	for item: Dictionary in items:
		var row := HBoxContainer.new()
		row.add_theme_constant_override("separation", 7)
		if _live_only:
			var plate := PanelContainer.new()
			plate.add_theme_stylebox_override("panel", _box(PHONE_CONTROL, PHONE_LINE, 13, 1))
			_watch_rows.add_child(plate)
			plate.add_child(row)
		else:
			_watch_rows.add_child(row)
		var details := VBoxContainer.new()
		details.size_flags_horizontal = Control.SIZE_EXPAND_FILL
		row.add_child(details)
		var display: String = str(item.get("name", "")).strip_edges()
		var title: String = "%s  ·  %s" % [display, item.symbol] if not display.is_empty() and display != item.symbol else item.symbol
		var watch_height := 56 if _live_only else (64 if _portrait_ui else 30)
		var open := _mobile_button(title, 100, watch_height) if _live_only else _button(title, 100, watch_height)
		open.flat = _live_only
		open.clip_text = true
		open.alignment = HORIZONTAL_ALIGNMENT_LEFT
		open.tooltip_text = "打开 %s 主图" % item.symbol
		open.pressed.connect(_open_from_watch.bind(item))
		details.add_child(open)
		var state := _label("", 12, MUTED)
		state.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
		state.mouse_filter = Control.MOUSE_FILTER_PASS
		if _live_only:
			var state_pad := _margin(10, 0, 0, 8)
			details.add_child(state_pad)
			state_pad.add_child(state)
		else:
			details.add_child(state)
		var key := WatchList.key(item)
		_watch_states[key] = {"label": state, "instrument": item}
		_update_watch_state(key)
		var remove := _mobile_button("★", 84, 78) if _live_only else _button("★", 60 if _portrait_ui else 32, watch_height)
		remove.flat = _live_only
		_style_watch_star(remove, item)
		remove.pressed.connect(_toggle_watch.bind(item))
		row.add_child(remove)


func _open_from_watch(instrument: Dictionary) -> void:
	if instrument.get("provider") != "okx":
		return
	_watch_popup.hide()
	_select_instrument(instrument)


func _visible_watches() -> Array[Dictionary]:
	var results: Array[Dictionary] = []
	for item: Dictionary in watch_list.items():
		if item.get("provider") == "okx":
			var listed := catalog.lookup_okx(item.symbol)
			results.append(item if listed.is_empty() else listed)
	return results


func _on_watch_list_changed() -> void:
	var items := _visible_watches()
	watch_monitor.set_items(items)
	_watch_button.text = "☆ 关注" if items.is_empty() else "★ 关注 %d" % items.size()
	_refresh_section_star()
	_refresh_market_browser()
	if _watch_popup.visible:
		_refresh_watch_popup()


func _update_watch_state(key: String) -> void:
	var entry: Dictionary = _watch_states.get(key, {})
	if entry.is_empty():
		return
	var description := watch_monitor.details(entry.instrument)
	entry.label.text = description.trim_suffix(" · 累计 上 0 / 下 0") if _live_only else description
	entry.label.tooltip_text = description


func _on_watch_alert(event: Dictionary) -> void:
	var body := str(event.get("message", ""))
	if body.is_empty():
		return
	var message := "%s · %s" % [str(event.get("title", "")), body]
	_watch_last_alert.text = message
	_watch_last_alert.tooltip_text = message
	_watch_last_alert.show()
	_set_status(message)


func _select_instrument(item: Dictionary) -> void:
	if _portrait_ui:
		search_input.release_focus()
	var provider_index: int = _provider_index(str(item.get("provider", "")))
	var code: String = str(item.get("symbol", "")).strip_edges().to_upper()
	if provider_index < 0 or code.is_empty():
		_set_status("请选择有效的交易标的")
		return
	_pending_market_selection = ""
	if item.provider == "okx":
		var listed := catalog.lookup_okx(code)
		if not listed.is_empty():
			item = listed
		_browser_market = item.get("market", BROWSER_MARKET)
	if _live_only:
		_close_mobile_picker()
	if mode == "live" and is_instance_valid(source) and code == symbol and item.provider == selected_instrument.get("provider"):
		search_input.text = ""
		_refresh_market_browser()
		return
	selected_instrument = item.duplicate()
	selected_instrument.symbol = code
	_last_selection[str(item.market)] = selected_instrument.duplicate()
	search_input.text = ""
	_apply_mode("live", false)
	_start_live()


func _app_mark() -> Control:
	var mark := PanelContainer.new()
	mark.size_flags_vertical = Control.SIZE_SHRINK_CENTER
	mark.custom_minimum_size = Vector2(48, 48) if _portrait_ui else Vector2(39, 39)
	mark.add_theme_stylebox_override("panel", _box(Color("#162c31"), Color("#305454"), 8, 1))
	var icon := Control.new()
	icon.draw.connect(_draw_mark.bind(icon))
	mark.add_child(icon)
	return mark


func _draw_mark(icon: Control) -> void:
	var mid: Vector2 = icon.size * 0.5
	var trace := PackedVector2Array([mid + Vector2(-12, 3), mid + Vector2(-7, 3), mid + Vector2(-4, -4),
		mid + Vector2(0, 8), mid + Vector2(5, -8), mid + Vector2(8, 0), mid + Vector2(12, 0)])
	icon.draw_polyline(trace, BUY, 1.8, true)


func _metric(parent: Control, title: String, ratio: float) -> VBoxContainer:
	var pad := _margin(12, 4, 10, 4) if _compact_ui else _margin(20, 10, 16, 11)
	if _portrait_ui:
		pad.add_theme_constant_override("margin_top", 1)
		pad.add_theme_constant_override("margin_bottom", 1)
	pad.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	pad.size_flags_stretch_ratio = ratio
	parent.add_child(pad)
	var column := VBoxContainer.new()
	column.add_theme_constant_override("separation", 0 if _portrait_ui else (1 if _compact_ui else 3))
	pad.add_child(column)
	column.add_child(_label(title, 11 if _portrait_ui else 13, TEXT))
	return column


func _metric_value(parent: Control, font_size: int, color: Color) -> Label:
	var label := _label("—", font_size - 4 if _portrait_ui else font_size, color)
	label.add_theme_font_override("font", mono)
	label.custom_minimum_size.y = 30 if _compact_ui else 33
	label.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	parent.add_child(label)
	return label


func _metric_detail(parent: Control) -> Label:
	var label := _label("等待数据", 10 if _portrait_ui else 11, MUTED)
	label.text_overrun_behavior = TextServer.OVERRUN_TRIM_ELLIPSIS
	parent.add_child(label)
	return label


func _label(value: String, font_size: int, color: Color) -> Label:
	var label := Label.new()
	label.text = value
	label.vertical_alignment = VERTICAL_ALIGNMENT_CENTER
	label.add_theme_font_size_override("font_size", roundi(font_size * 1.34) if _portrait_ui else font_size)
	label.add_theme_color_override("font_color", color)
	label.mouse_filter = Control.MOUSE_FILTER_IGNORE
	return label


func _button(value: String, width: int, height: int) -> Button:
	var button := Button.new()
	button.text = value
	_style_button(button, width, height)
	return button


func _style_button(button: Button, width: int, height: int) -> void:
	button.custom_minimum_size = Vector2(width, height)
	button.add_theme_font_size_override("font_size", 20 if _portrait_ui else 13)
	button.add_theme_color_override("font_color", TEXT)
	button.add_theme_color_override("font_hover_color", INK)
	button.add_theme_color_override("font_pressed_color", Color("#a3f3db"))
	button.add_theme_color_override("font_disabled_color", Color("#566879"))
	button.add_theme_stylebox_override("normal", _box(Color("#131e28"), EDGE, 5, 1, 9))
	button.add_theme_stylebox_override("hover", _box(Color("#1b2b36"), Color("#3a5265"), 5, 1, 9))
	button.add_theme_stylebox_override("pressed", _box(Color("#1c3737"), Color("#385e59"), 5, 1, 9))
	button.add_theme_stylebox_override("disabled", _box(Color("#111b22"), Color("#1c2a34"), 5, 1, 9))
	button.add_theme_stylebox_override("focus", _box(Color.TRANSPARENT, Color("#75a7bd"), 5, 1))
	button.mouse_default_cursor_shape = Control.CURSOR_POINTING_HAND


func _box(fill: Color, border: Color, radius: int, bw: int = 0, padding: int = 0) -> StyleBoxFlat:
	var box := StyleBoxFlat.new()
	box.bg_color = fill
	box.border_color = border
	box.set_border_width_all(bw)
	box.set_corner_radius_all(radius)
	box.content_margin_left = padding
	box.content_margin_right = padding
	return box


func _separator(vertical: bool = false, gap: int = 0) -> MarginContainer:
	var container := _margin(2 if vertical else 0, gap, 2 if vertical else 0, gap)
	var rule := ColorRect.new()
	rule.color = EDGE
	rule.custom_minimum_size = Vector2(1, 0) if vertical else Vector2(0, 1)
	rule.mouse_filter = Control.MOUSE_FILTER_IGNORE
	container.mouse_filter = Control.MOUSE_FILTER_IGNORE
	container.add_child(rule)
	return container


func _margin(left: int, top: int, right: int, bottom: int) -> MarginContainer:
	var box := MarginContainer.new()
	box.add_theme_constant_override("margin_left", left)
	box.add_theme_constant_override("margin_top", top)
	box.add_theme_constant_override("margin_right", right)
	box.add_theme_constant_override("margin_bottom", bottom)
	return box


func _spacer(parent: Control) -> void:
	var spacer := Control.new()
	spacer.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	spacer.mouse_filter = Control.MOUSE_FILTER_IGNORE
	parent.add_child(spacer)


func _legend_item(parent: Control, color: Color, label: String, dashed: bool = false) -> void:
	var row := HBoxContainer.new()
	row.add_theme_constant_override("separation", 6)
	parent.add_child(row)
	var strokes := HBoxContainer.new()
	strokes.add_theme_constant_override("separation", 2)
	strokes.size_flags_vertical = Control.SIZE_SHRINK_CENTER
	row.add_child(strokes)
	for index in (3 if dashed else 1):
		var icon := ColorRect.new()
		icon.color = color
		icon.custom_minimum_size = Vector2(4, 2) if dashed else (Vector2(14, 3) if color == BLUE else Vector2(8, 8))
		icon.mouse_filter = Control.MOUSE_FILTER_IGNORE
		strokes.add_child(icon)
	row.add_child(_label(label, 12, TEXT))


func _apply_mode(value: String, activate: bool = true) -> void:
	if _live_only and value != "live":
		return
	if value == "live" and activate:
		var target: Dictionary = _last_selection.get(_browser_market, {})
		if target.is_empty():
			var candidates: Array[Dictionary] = catalog.popular(_browser_market)
			if candidates.is_empty():
				_set_status("请先查找交易代码")
				return
			target = candidates.front()
		if mode != "live" or target != selected_instrument or not is_instance_valid(source):
			_select_instrument(target)
		return
	if activate and value == mode:
		return
	_stop_source()
	mode = value
	symbol = "DEMO" if value == "demo" else str(selected_instrument.get("symbol", "—")) if value == "live" else "—"
	_set_units()
	for key: String in _source_buttons:
		_source_buttons[key].set_pressed_no_signal(key == value)
	if replay_controls != null:
		replay_controls.visible = value == "replay"
		pause_button.disabled = true
		pause_button.text = "暂停"
	connect_button.visible = value == "live"
	connect_button.text = "连接"
	_set_section_symbol(symbol)
	section_name.text = _instrument_caption(selected_instrument) if value == "live" else ""
	section_name.tooltip_text = section_name.text
	_refresh_section_star()
	_reset_cross_market_status()
	chart.allow_forecast = value != "live"
	chart.simulated_tape = value == "demo"
	chart.unavailable_message = "等待实时成交" if value == "live" else ""
	var pilot := _is_trading_pilot_selected()
	_projection_selector.visible = not pilot
	_pilot_horizon_selector.visible = pilot
	chart.forecast_seconds = _pilot_horizon_selector.get_selected_id() if pilot else _projection_selector.get_selected_id() * 60
	if pilot:
		chart.unavailable_message = _pilot_chart_hint()
	_paint_trading_pilot()
	_update_badge()
	if value == "demo":
		_set_status("正在加载模拟逐笔成交")
		if activate:
			_start_demo()
	elif value == "live":
		_set_status("正在加载 %s 行情" % symbol)
	else:
		_set_status("打开逐笔成交 CSV 后开始回放")
	chart.set_interval(300_000 if _live_only else 1_800_000)
	_refresh_market_browser()


func _close_source() -> void:
	_suspend_pilot_streams("行情页已关闭")
	watch_monitor.set_foreground({}, null)
	if is_instance_valid(source):
		var previous := source
		source = null
		previous.stop()
		previous.queue_free()
	_connection_health.clear()
	_http_market_state.clear()
	if _live_only:
		_cancel_mobile_https_probe()
		_sampled_model.clear()
		chart.model = model
		chart.allow_forecast = false
		chart.unavailable_message = "等待实时成交"
		_dirty = true
	_reset_cross_market_status()
	_paint_trading_pilot()


func _exit_tree() -> void:
	_suspend_pilot_streams("行情页已关闭")


func _stop_source() -> void:
	_close_source()
	model.clear()
	_history_info.clear()
	_replay_finished = false
	_replay_asset.clear()
	_gap_issue = false
	_live_dataset = ""
	_replay_path = ""
	_dirty = true


func _new_source(path: String) -> Node:
	var script: Script = load(path)
	if script == null:
		_set_status("无法加载行情适配器")
		return null
	var node: Node = script.new()
	add_child(node)
	source = node
	node.trade_received.connect(_on_trade)
	node.quote_received.connect(_on_quote)
	node.status_changed.connect(_set_status)
	node.history_completed.connect(_on_history)
	if node.has_signal("trade_removed"):
		node.connect("trade_removed", _on_trade_removed)
	if node.has_signal("playback_finished"):
		node.connect("playback_finished", _on_playback_finished)
	return node


func _start_demo() -> void:
	var node: Node = _new_source("res://data/demo_feed.gd")
	if node != null:
		node.start(symbol)


func _connect_button_pressed() -> void:
	if is_instance_valid(source):
		_close_source()
		connect_button.text = "连接"
		_set_status("已断开实时行情")
	else:
		_start_live()


func _provider_index(id: String) -> int:
	for index in LIVE_PROVIDERS.size():
		if LIVE_PROVIDERS[index].id == id:
			return index
	return -1


func _selected_provider() -> Dictionary:
	var index: int = _provider_index(str(selected_instrument.get("provider", "")))
	return LIVE_PROVIDERS[index if index >= 0 else _provider_index(DEFAULT_PROVIDER)]


func _set_units() -> void:
	_prices_unit = ""
	_amount_unit = "股"
	_quote_size_unit = "股"
	var asset: Dictionary = selected_instrument if mode == "live" else _replay_asset
	if not asset.is_empty():
		match asset.get("provider", ""):
			"alpaca":
				_prices_unit = "USD"
				_quote_size_unit = "整手"
			"ashare":
				_prices_unit = "CNY"
			"okx":
				var pair := str(asset.symbol).split("-")
				_amount_unit = asset.get("base_ccy", pair[0])
				_prices_unit = asset.get("quote_ccy", OKXFeed.quotation_unit(asset.symbol))
				_quote_size_unit = _amount_unit
	chart.amount_unit = _amount_unit
	chart.price_unit = _prices_unit
	chart.forecast_instrument = str(asset.get("symbol", ""))
	chart.interval_applies_to_market = mode == "live" and _selected_provider().id == "alpaca"


func _start_live() -> void:
	var provider: Dictionary = _selected_provider()
	if selected_instrument.is_empty():
		_set_status("请选择要打开的标的")
		return
	chart.follow_latest()
	if provider.id == "alpaca" and (OS.get_environment("APCA_API_KEY_ID").is_empty()
			or OS.get_environment("APCA_API_SECRET_KEY").is_empty()):
		_set_status("缺少 Alpaca 密钥。请设置 APCA_API_KEY_ID 和 APCA_API_SECRET_KEY 后重启。")
		return
	var node: Node = _new_source(provider.script)
	if node != null:
		_reset_cross_market_status(true)
		watch_monitor.set_foreground(selected_instrument, node)
		if provider.id == "okx":
			node.connection_health_changed.connect(_on_okx_connection_health.bind(node))
			node.start(symbol, false, true, OKXNetworkSettings.endpoints(_network_settings))
			_connection_health = node.connection_health()
		else:
			node.start(symbol)
		if _live_only and provider.id == "okx":
			var fallback := OKXHTTPFallback.new()
			node.add_child(fallback)
			fallback.trade_received.connect(_on_sample_trade.bind(node))
			fallback.quote_received.connect(_on_sample_quote.bind(node))
			fallback.state_changed.connect(_on_http_market_state.bind(node))
			fallback.start(node, symbol)
		_live_dataset = str(node.get("feed_name"))
		connect_button.text = "断开"
		_update_badge()


func _open_replay_dialog() -> void:
	open_file.popup_centered_ratio(0.66)


func _start_replay(path: String) -> void:
	if _live_only:
		return
	_stop_source()
	_replay_path = path
	symbol = path.get_file().get_basename()
	_replay_asset = _replay_asset_from_stem(symbol)
	_set_units()
	_set_section_symbol(symbol)
	section_name.text = str(_replay_asset.get("name", "逐笔成交回放"))
	section_name.tooltip_text = ""
	_refresh_section_star()
	pause_button.text = "暂停"
	pause_button.disabled = true
	chart.follow_latest()
	var node: Node = _new_source("res://data/replay_feed.gd")
	if node != null:
		node.start(path, float(replay_speed.get_selected_id()))


func set_cross_market_status(symbol_code: String, text: String, detail: String = "") -> void:
	if not _is_cross_market_live() or not is_instance_valid(source) or symbol_code != symbol:
		return
	_cross_market_label.text = "跨市场 · %s" % text if not text.is_empty() else "跨市场 · 等待报价"
	_cross_market_label.tooltip_text = detail if not detail.is_empty() else _cross_market_label.text


func _reset_cross_market_status(connecting: bool = false) -> void:
	_cross_market_label.visible = _is_cross_market_live() and chart.following
	_cross_market_label.text = "跨市场 · 等待报价" if connecting else "跨市场 · 等待连接"
	_cross_market_label.tooltip_text = _cross_market_label.text


func _is_cross_market_live() -> bool:
	return mode == "live" and selected_instrument.get("provider") == "okx" \
		and not WatchMonitor.quotes_only(selected_instrument)


static func _product_label(item: Dictionary) -> String:
	var label := InstrumentCatalog.kind_label(item)
	if not label.is_empty():
		return label
	return "永续" if str(item.get("symbol", "")).ends_with("-SWAP") else "现货"


static func _instrument_caption(item: Dictionary) -> String:
	if item.is_empty():
		return ""
	var name: String = item.get("name", "")
	if item.get("market") == OKX_OPTIONS:
		var date := str(item.symbol).get_slice("-", 2)
		var side := "看涨" if item.get("opt_type", str(item.symbol).get_slice("-", 4)) == "C" else "看跌"
		return "%s · 20%s/%s/%s · 行权 %s" % [side, date.substr(0, 2), date.substr(2, 2), date.substr(4, 2),
			str(item.symbol).get_slice("-", 3)]
	if item.get("market") == OKX_STOCKS:
		return "%s · %s" % [name, _product_label(item)] if not name.is_empty() else _product_label(item)
	return name


func _set_section_symbol(value: String) -> void:
	var font_size := 15 if value.length() > 13 else 19
	if _portrait_ui:
		font_size = 22 if value.length() > 13 else 26
	section_symbol.add_theme_font_size_override("font_size", font_size)
	section_symbol.custom_minimum_size.x = clampf(mono.get_string_size(value, HORIZONTAL_ALIGNMENT_LEFT, -1, font_size).x + 12.0,
		120.0, 328.0 if _portrait_ui else 220.0)
	section_symbol.text = value
	section_symbol.tooltip_text = value


func _replay_asset_from_stem(stem: String) -> Dictionary:
	var tag: String = RegEx.create_from_string("_\\d{4}-\\d{2}-\\d{2}$").sub(stem.to_upper(), "")
	tag = tag.replace(".XSHG", ".SH").replace(".XSHE", ".SZ")
	var listed := catalog.lookup_okx(tag)
	if not listed.is_empty():
		return listed
	var category := "crypto" if "-" in tag else "stocks"
	for record: Dictionary in catalog.search(category, tag):
		if record.symbol == tag and (category == "crypto" or record.name != tag or record.provider == "ashare"):
			return record
	return {}


func _toggle_replay() -> void:
	if mode != "replay" or not is_instance_valid(source) or pause_button.disabled:
		return
	if _replay_finished:
		_start_replay(_replay_path)
		return
	var paused: bool = not source.is_paused()
	source.set_paused(paused)
	pause_button.text = "继续" if paused else "暂停"
	_update_badge()


func _set_replay_speed(index: int) -> void:
	if is_instance_valid(source) and mode == "replay":
		source.set_speed(float(replay_speed.get_item_id(index)))


func _on_trade(trade: Dictionary) -> void:
	model.add_trade(trade)
	if _pilot_can_record(trade):
		trading_pilot.note_trade(symbol, trade)
		fast_guidance.note_trade(symbol, trade)
	_dirty = true


func _on_trade_removed(id: String) -> void:
	if model.remove_trade(id):
		_dirty = true


func _on_quote(quote: Dictionary) -> void:
	model.add_quote(quote)
	if _pilot_can_record(quote):
		trading_pilot.note_quote(symbol, quote)
		fast_guidance.note_quote(symbol, quote)
	_dirty = true


func _is_trading_pilot_selected() -> bool:
	return mode == "live" and symbol == PILOT_SYMBOL and selected_instrument.get("provider") == "okx"


func _pilot_can_record(record: Dictionary) -> bool:
	return _pilot_foreground and _is_trading_pilot_selected() and source is OKXFeed and record.get("source") == "live"


func _pilot_has_live_book() -> bool:
	if not _pilot_foreground or not _is_trading_pilot_selected() or not source is OKXFeed:
		return false
	var quote: Dictionary = _connection_health.get("quote", {})
	return quote.get("state") == "online" and bool(quote.get("has_data", false))


func _update_trading_pilot() -> void:
	var trades: Dictionary = _connection_health.get("trade", {})
	var now_ms := roundi(Time.get_unix_time_from_system() * 1000.0)
	var live := _pilot_has_live_book() and not _showing_http_sample()
	var context := {
		"symbol": symbol,
		"live": live,
		"book": live,
		"trades_online": trades.get("state") == "online",
		"horizon_seconds": chart.forecast_seconds,
	}
	var use_paper_trial: bool = chart.forecast_seconds == PILOT_HORIZON_SECONDS
	context.allow_entries = use_paper_trial and chart.following and not fast_guidance.has_active_window(now_ms)
	_pilot_snapshot = trading_pilot.update(now_ms, context)
	if not use_paper_trial:
		context.allow_entries = chart.following and not trading_pilot.has_pending_trial()
		_fast_snapshot = fast_guidance.update(now_ms, context)
	_paint_trading_pilot()


func _suspend_pilot_streams(reason: String) -> void:
	trading_pilot.suspend(reason)
	fast_guidance.suspend()
	_pilot_snapshot = {}
	_fast_snapshot = {}


func _paint_trading_pilot() -> void:
	if _pilot_bar == null:
		return
	var selected := _is_trading_pilot_selected()
	_pilot_bar.visible = selected
	if _pilot_details != null:
		_pilot_details.visible = selected
	if not selected:
		return
	if chart.forecast_seconds != PILOT_HORIZON_SECONDS:
		_paint_fast_guidance()
		return
	var state: String = _pilot_snapshot.get("state", "collecting")
	var direction: String = _pilot_snapshot.get("direction", "")
	var expires := int(_pilot_snapshot.get("expiry_ts", 0))
	var entered := _pilot_snapshot.has("entry_px")
	var next_action := expires if entered else int(_pilot_snapshot.get("entry_due", expires))
	var now_ms := roundi(Time.get_unix_time_from_system() * 1000.0)
	var caption := "观望 · 等待实时盘口"
	var detail := "等待实时盘口与连续样本。"
	var edges := ""
	var expiry := ""
	var color := TEXT
	if _pilot_snapshot.has("net_edge_bp"):
		edges = "预期毛优势 %.2f bp · 估计成本 %.2f bp · 预期净优势 %+.2f bp" % [
			float(_pilot_snapshot.gross_edge_bp), float(_pilot_snapshot.cost_bp), float(_pilot_snapshot.net_edge_bp)]
	if not chart.following:
		caption = "回到最新查看"
		detail = "回到最新查看纸面试运行状态。"
	elif _showing_http_sample():
		caption = "观望 · HTTPS 采样"
		detail = "等待 WebSocket 实时盘口恢复。"
	elif _pilot_has_live_book():
		if state == "candidate" and direction in ["up", "down"] and next_action > now_ms:
			var side := "向上" if direction == "up" else "向下"
			caption = ("持仓 · " if entered else "候选") + side
			color = TapeChart.FORECAST_UP if direction == "up" else TapeChart.FORECAST_DOWN
			var title := "计划平仓" if entered else "进场有效至"
			expiry = "%s %s UTC" % [title, TapeChart.time_text(next_action, false, true)]
			detail = str(_pilot_snapshot.get("reason", "纸面候选")) + "\n" + edges
		elif state == "expired" and expires > now_ms:
			caption = "观望 · 纸面候选已结束"
			detail = "上一笔纸面候选已结束。"
		elif state in ["expired", "candidate"]:
			caption = "观望 · 候选已到期"
			detail = "上一笔纸面候选已到期。"
		elif state == "stale":
			caption = "观望 · 等待新报价"
			detail = "盘口报价暂未达到试运行的时效要求。"
		elif state == "no_trade":
			caption = "观望"
			detail = "当前未达到纸面候选条件。"
		else:
			caption = "验证中"
			detail = "正在记录盘口和成交样本。"
		var reason: String = _pilot_snapshot.get("reason", "")
		if not reason.is_empty() and expiry.is_empty():
			detail = reason
		if state == "no_trade" and not edges.is_empty():
			detail += "\n" + edges
	_pilot_status.text = "15 分钟纸面 · %s" % caption
	if _pilot_status.get_theme_color("font_color") != color:
		_pilot_status.add_theme_color_override("font_color", color)
	_pilot_expiry.text = expiry
	if not _live_only and not expiry.is_empty() and not edges.is_empty():
		_pilot_expiry.text += "  ·  预期净 %+.2f bp  ·  估计成本 %.2f bp" % [
			float(_pilot_snapshot.net_edge_bp), float(_pilot_snapshot.cost_bp)]
	_pilot_expiry.visible = not expiry.is_empty()
	var validation: String = _pilot_snapshot.get("validation_status", "sampling")
	var validation_text := "验证样本收集中"
	if validation == "failed":
		validation_text = "历史验证未通过"
		_pilot_status.text += " · 回测未通过"
	elif validation == "passed":
		validation_text = "历史验证通过"
	var validation_count := int(_pilot_snapshot.get("validation_count", 0))
	if validation_count > 0:
		validation_text += " · %d 笔 · 平均净结果 %+.2f bp" % [
			validation_count, float(_pilot_snapshot.get("validation_net_bp", 0.0))]
	var settled := int(_pilot_snapshot.get("settled_count", 0))
	validation_text += "\n纸面已结算 %d 笔" % settled
	if settled > 0:
		validation_text += " · 平均净结果 %+.2f bp" % float(_pilot_snapshot.get("mean_net_bp", 0.0))
	_pilot_bar.tooltip_text = "%s\n%s\n%s" % [_pilot_status.text, detail, validation_text]
	if not expiry.is_empty():
		_pilot_bar.tooltip_text += "\n" + expiry
	if _pilot_details != null:
		_pilot_details.text = "%s\n%s" % [detail, validation_text]


func _paint_fast_guidance() -> void:
	var state: String = _fast_snapshot.get("state", "collecting")
	var validation: String = _fast_snapshot.get("validation_status", "sampling")
	var direction: String = _fast_snapshot.get("direction", "")
	var origin := int(_fast_snapshot.get("origin_ts", 0))
	var expires := int(_fast_snapshot.get("expiry_ts", 0))
	var now_ms := roundi(Time.get_unix_time_from_system() * 1000.0)
	var caption := "观望 · 等待实时盘口"
	var detail := "短周期观察使用 OKX WebSocket 实时盘口。"
	var expiry := ""
	var color := TEXT
	if not chart.following:
		caption = "回到最新查看"
		detail = "回到最新查看短周期方向。"
	elif _showing_http_sample():
		caption = "观望 · HTTPS 采样"
		detail = "等待 WebSocket 实时盘口恢复。"
	elif _pilot_has_live_book():
		if validation == "passed" and state == "candidate" and direction in ["up", "down"] and expires > now_ms:
			caption = "候选向上" if direction == "up" else "候选向下"
			color = TapeChart.FORECAST_UP if direction == "up" else TapeChart.FORECAST_DOWN
			expiry = "有效至 %s UTC" % TapeChart.time_text(expires, false, true)
			detail = "观察时点 %s UTC" % TapeChart.time_text(origin, false, true)
			var hold_until := int(_fast_snapshot.get("hold_until_ts", 0))
			if hold_until > 0:
				detail += " · 观察目标 %s UTC" % TapeChart.time_text(hold_until, false, true)
			detail += "\n估计成本 %.2f bp · 预期净优势 %+.2f bp" % [
				float(_fast_snapshot.get("cost_bp", 0.0)), float(_fast_snapshot.get("net_edge_bp", 0.0))]
		elif state == "stale":
			caption = "观望 · 等待新报价"
			detail = "盘口已过期或暂不可用。"
		elif validation != "passed":
			caption = "观望 · 仅研究"
			detail = "留出验证通过后才显示候选方向。"
		elif state in ["expired", "candidate"]:
			caption = "观望 · 候选已到期"
			detail = "等待下一次方向观察。"
		else:
			caption = "观望"
			detail = "当前未达到方向信号条件。"
		var reason: String = _fast_snapshot.get("reason", "")
		if not reason.is_empty() and state != "candidate" and expiry.is_empty():
			detail = reason
	if validation != "passed" and "仅研究" not in caption:
		caption += " · 仅研究"
	var result := "留出验证积累中"
	if validation == "failed":
		result = "留出验证未通过"
	elif validation == "passed":
		result = "留出验证通过"
	var tested := int(_fast_snapshot.get("validation_count", 0))
	if validation != "sampling" or tested > 0:
		result += " · %d 笔" % tested
	var complete_days := int(_fast_snapshot.get("validation_days", 0))
	var sample_days := int(_fast_snapshot.get("validation_sample_days", complete_days))
	var sample_hours := float(_fast_snapshot.get("validation_sample_hours", 0.0))
	if sample_days > 0:
		result += " · %d 个完整日" % complete_days
	if sample_hours > 0.0 and not is_equal_approx(sample_hours, complete_days * 24.0):
		result += " · 覆盖 %.1f 小时" % sample_hours
	var metrics := PackedStringArray()
	var accuracy := float(_fast_snapshot.get("validation_accuracy", -1.0))
	var win_rate := float(_fast_snapshot.get("validation_win_rate", -1.0))
	if tested > 0 and accuracy >= 0.0 and accuracy <= 1.0:
		metrics.append("方向命中 %.1f%%" % (accuracy * 100.0))
	if tested > 0 and win_rate >= 0.0 and win_rate <= 1.0:
		metrics.append("扣费盈利 %.1f%%" % (win_rate * 100.0))
	if tested > 0 and _fast_snapshot.has("validation_net_bp"):
		metrics.append("平均净结果 %+.2f bp" % float(_fast_snapshot.validation_net_bp))
	if not metrics.is_empty():
		result += "\n" + " · ".join(metrics)
	_pilot_status.text = "%d 分钟方向 · %s" % [chart.forecast_seconds / 60.0, caption]
	if _pilot_status.get_theme_color("font_color") != color:
		_pilot_status.add_theme_color_override("font_color", color)
	_pilot_expiry.text = expiry
	if not _live_only and not expiry.is_empty():
		_pilot_expiry.text += "  ·  预期净 %+.2f bp" % float(_fast_snapshot.get("net_edge_bp", 0.0))
	_pilot_expiry.visible = not expiry.is_empty()
	_pilot_bar.tooltip_text = "%s\n%s\n%s" % [_pilot_status.text, detail, result]
	if not expiry.is_empty():
		_pilot_bar.tooltip_text += "\n" + expiry
	if _pilot_details != null:
		_pilot_details.text = "%s\n%s" % [detail, result]


func _on_okx_connection_health(health: Dictionary, feed: Node) -> void:
	if feed != source:
		return
	var was_live := _has_live_okx_trades()
	var had_pilot_book := _pilot_has_live_book()
	_connection_health = health
	if had_pilot_book and not _pilot_has_live_book():
		_suspend_pilot_streams("实时盘口连接中断")
	_update_data_transport()
	_update_badge()
	_paint_trading_pilot()
	if is_instance_valid(_mobile_network) and _mobile_network.visible and not is_instance_valid(_network_probe):
		if was_live != _has_live_okx_trades():
			_probe_mobile_https()


func _on_sample_trade(trade: Dictionary, feed: Node) -> void:
	if feed == source and not _has_live_okx_trades() and not _pilot_has_live_book() and _sampled_model.add_trade(trade):
		_dirty = true
		_update_data_transport()


func _on_sample_quote(quote: Dictionary, feed: Node) -> void:
	if feed == source and not _has_live_okx_trades() and not _pilot_has_live_book() and _sampled_model.add_quote(quote):
		_dirty = true
		_update_data_transport()


func _on_http_market_state(state: Dictionary, feed: Node) -> void:
	if feed != source:
		return
	_http_market_state = state
	if state.get("state") == "idle" and (_has_live_okx_trades() or _has_live_quote_view()):
		_sampled_model.clear()
	_update_data_transport()
	_update_badge()


func _showing_http_sample() -> bool:
	return _live_only and chart.model == _sampled_model


func _has_live_okx_trades() -> bool:
	var trade: Dictionary = _connection_health.get("trade", {})
	return trade.get("state") == "online" and bool(trade.get("has_data", false))


func _has_live_option_book() -> bool:
	return OKXHTTPFallback.has_streaming_option_book(symbol, _connection_health)


func _has_live_quote_view() -> bool:
	return _has_live_option_book() or _pilot_has_live_book()


func _update_data_transport() -> void:
	var sampled: bool = is_instance_valid(source) and not _has_live_okx_trades() and not _has_live_quote_view() \
		and _http_market_state.get("state") in ["active", "unreachable"] \
		and (not _sampled_model.latest_trade().is_empty() or not _sampled_model.latest_quote.is_empty())
	var displayed := _sampled_model if sampled else model
	if chart.model == displayed:
		return
	chart.model = displayed
	if sampled:
		chart.allow_forecast = false
		chart.unavailable_message = "HTTPS 采样期间暂停预测"
	chart.follow_latest()
	_dirty = true


func _on_history(info: Dictionary) -> void:
	if info.get("initial", true):
		_history_info = info.duplicate()
	elif not info.get("ok", true) or info.get("truncated", false):
		_gap_issue = true
	if mode == "replay":
		pause_button.disabled = not bool(info.get("succeeded", false))
	_dirty = true


func _on_playback_finished() -> void:
	_replay_finished = true
	pause_button.text = "重播"
	_update_badge()


func _set_status(value: String) -> void:
	_notice = value
	if _live_only and not _pending_market_selection.is_empty() and selected_instrument.is_empty():
		section_name.text = value
	_update_badge()


func _update_badge() -> void:
	if status_label == null:
		return
	if _live_only:
		var connected := _has_live_okx_trades()
		var http_state: String = _http_market_state.get("state", "idle")
		var ws_state: String = _connection_health.get("state", "queued")
		var tag: String = "○  未连接"
		var tone: Color = MUTED
		if connected:
			tag = "●  OKX 实时"
			tone = BUY
		elif _has_live_quote_view():
			tag = "●  实时盘口"
			tone = BUY
		elif http_state == "active":
			tag = "○  HTTPS 采样"
			tone = AMBER
		elif _showing_http_sample():
			tag = "○  采样中断"
			tone = SELL
		elif is_instance_valid(source):
			if ws_state == "failed" and http_state in ["unreachable", "idle"]:
				tag = "○  行情不可用"
				tone = SELL
			elif ws_state == "retrying" or http_state == "unreachable":
				tag = "○  连接重试"
				tone = AMBER
			elif ws_state == "online":
				tag = "○  已订阅 · 等成交"
			else:
				tag = "○  连接中"
		mode_label.text = tag
		mode_label.add_theme_color_override("font_color", tone)
		status_label.text = str(_http_market_state.get("message", _notice)) if _showing_http_sample() else _notice
		status_label.tooltip_text = status_label.text
		_update_network_status()
		return
	var tag: String = "模拟行情"
	var tone: Color = AMBER
	if mode == "live":
		tag = "%s · 实时" % _live_dataset if not _live_dataset.is_empty() else str(_selected_provider().name)
		if _has_live_quote_view() and not _has_live_okx_trades():
			tag = "OKX · 实时盘口"
			tone = BUY
		elif is_instance_valid(source) and source.get("is_streaming") == true:
			tone = BUY
		else:
			tag += " · 未订阅"
			tone = TEXT
	elif mode == "replay":
		tag = "CSV 回放"
		tone = BLUE
		if is_instance_valid(source) and not _replay_finished and source.is_paused():
			tag += " · 已暂停"
	mode_label.text = tag
	mode_label.add_theme_color_override("font_color", tone)
	status_label.text = "●   %s" % _notice
	status_label.tooltip_text = _notice


func _update_network_status() -> void:
	if _network_ws_label == null:
		return
	var route := "直连 OKX" if str(_network_settings.get("relay_url", "")).is_empty() else "HTTPS 中转"
	var ws: String = str(_connection_health.get("message", "")).strip_edges()
	if not is_instance_valid(source):
		ws = "当前未连接。"
	elif ws.is_empty():
		ws = "正在检测逐笔成交与买卖盘。"
	_network_ws_label.text = "%s · WebSocket\n%s" % [route, ws]
	var http_state: String = _http_market_state.get("state", "idle")
	match http_state:
		"active":
			_network_http_label.text = "%s。显示交易所时间，数据可能延迟。" % _http_market_state.get("message", "HTTPS 采样进行中")
		"unreachable":
			_network_http_label.text = str(_http_market_state.get("message", "HTTPS 采样暂不可用。"))
		_:
			_network_http_label.text = "逐笔连接中断时自动尝试 HTTPS 采样。"


func _select_window(span: int) -> void:
	chart.set_interval(span)


func _select_horizon(index: int, selector: OptionButton) -> void:
	chart.forecast_seconds = selector.get_item_id(index) * 60
	chart.refresh()


func _select_pilot_horizon(index: int) -> void:
	chart.forecast_seconds = _pilot_horizon_selector.get_item_id(index)
	_fast_snapshot = {}
	chart.unavailable_message = _pilot_chart_hint()
	_update_trading_pilot()
	chart.refresh()


func _pilot_chart_hint() -> String:
	return "15 分钟纸面试运行见上方" if chart.forecast_seconds == PILOT_HORIZON_SECONDS else "短周期方向观察见上方"


func _jump_to_latest() -> void:
	chart.follow_latest()


func _unhandled_key_input(event: InputEvent) -> void:
	if not event.is_pressed() or event.is_echo():
		return
	if event is InputEventKey and event.keycode == KEY_HOME:
		_jump_to_latest()
	elif event is InputEventKey and event.keycode == KEY_SPACE:
		_toggle_replay()
	elif event is InputEventKey and event.keycode == KEY_F and event.ctrl_pressed:
		if _live_only:
			_open_mobile_picker()
		search_input.grab_focus()


func _notification(what: int) -> void:
	if not _live_only or not is_node_ready():
		return
	if what in [NOTIFICATION_APPLICATION_PAUSED, NOTIFICATION_APPLICATION_RESUMED]:
		_pilot_foreground = what == NOTIFICATION_APPLICATION_RESUMED
		if not _pilot_foreground:
			_suspend_pilot_streams("行情页进入后台")
			_paint_trading_pilot()
		if is_instance_valid(source):
			source.set_foreground(_pilot_foreground)
		return
	if what != NOTIFICATION_WM_GO_BACK_REQUEST:
		return
	if _watch_popup.visible:
		_watch_popup.hide()
	elif _mobile_network.visible:
		_close_mobile_network()
	elif _mobile_picker.visible:
		_close_mobile_picker()
	elif _mobile_details.visible:
		_close_mobile_details()
	else:
		get_tree().quit()


func _paint_summary() -> void:
	for span: int in _view_buttons:
		_view_buttons[span].set_pressed_no_signal(chart.interval_ms == span)
	follow_button.text = "跟随最新" if chart.following else "回到最新"
	follow_button.disabled = chart.following
	var sampled := _showing_http_sample()
	_cross_market_label.visible = _is_cross_market_live() and chart.following and not sampled
	_paint_trading_pilot()
	var frame: Dictionary = chart.frame
	_paint_observed_trend(chart.observed_trend)
	var current: Dictionary = chart.latest_trade_snapshot
	var displayed: MarketModel = chart.model
	var quote: Dictionary = displayed.latest_quote
	if current.is_empty():
		last_price_value.text = "—"
		last_price_detail.text = "等待 OKX 成交" if _live_only else "等待成交"
	else:
		last_price_value.text = TapeChart.price_text(current.price)
		last_price_detail.text = "%s UTC    %s" % [TapeChart.time_text(current.ts, true, true), _prices_unit]
	if _live_only:
		var price_size := 59 if last_price_value.text.length() <= 13 else 45
		last_price_value.add_theme_font_size_override("font_size", price_size)
		_mobile_price_unit.text = _prices_unit
		if not current.is_empty():
			var label := "采样成交" if sampled else "最新成交"
			last_price_detail.text = "%s  %s UTC" % [label, TapeChart.time_text(current.ts, false, true)]
		elif _has_live_quote_view() and not quote.is_empty():
			var bid := TapeChart.price_text(quote.bid) if quote.bid > 0.0 else "—"
			var ask := TapeChart.price_text(quote.ask) if quote.ask > 0.0 else "—"
			last_price_detail.text = "买一 / 卖一  %s / %s  · 等待成交" % [bid, ask]
	if int(frame.get("count", 0)) == 0:
		pressure_value.text = "—"
		pressure_detail.text = "当前窗口无成交"
		pressure_detail.tooltip_text = ""
		volume_value.text = "—"
		volume_detail.text = "当前窗口无成交"
		volume_detail.tooltip_text = ""
	else:
		var net: float = float(frame.buy) - float(frame.sell)
		var color: Color = TEXT if net == 0.0 else (BUY if net > 0 else SELL)
		pressure_value.add_theme_color_override("font_color", color)
		pressure_value.text = ("+" if net > 0 else "") + TapeChart.quantity(net)
		pressure_detail.text = "买 %s %s  /  卖 %s %s" % [TapeChart.quantity(frame.buy), _amount_unit,
			TapeChart.quantity(frame.sell), _amount_unit]
		if _live_only:
			pressure_detail.text = pressure_detail.text.replace("  /  ", "\n")
		pressure_detail.tooltip_text = pressure_detail.text
		volume_value.text = TapeChart.quantity(frame.total_volume)
		volume_detail.text = "%d 笔 · 方向未知 %.1f%%" % [frame.count, 100.0 * float(frame.unknown) / float(frame.total_volume)]
		if sampled:
			volume_detail.text = "采样 " + volume_detail.text
		if frame.inferred > 0:
			volume_detail.text += " · 估算 %.1f%%" % (100.0 * float(frame.inferred) / float(frame.total_volume))
		volume_detail.tooltip_text = volume_detail.text
	if not quote.is_empty() and (float(quote.bid) > 0.0 or float(quote.ask) > 0.0):
		var bid: String = TapeChart.price_text(quote.bid) if quote.bid > 0.0 else "—"
		var ask: String = TapeChart.price_text(quote.ask) if quote.ask > 0.0 else "—"
		quote_value.text = "%s / %s" % [bid, ask]
		var spread: String = "单边报价"
		if quote.bid > 0.0 and quote.ask > 0.0:
			spread = "价差 %s" % TapeChart.price_text(float(quote.ask) - float(quote.bid)) if quote.ask >= quote.bid else "报价交叉"
		var receipt: String = "接收 " if quote.get("time_basis", "") == "received" else ""
		quote_detail.text = "%s  ·  %s%s UTC" % [spread, receipt, TapeChart.time_text(quote.ts, false, true)]
		quote_detail.tooltip_text = "买一量 / 卖一量  %s / %s %s  ·  %s%s UTC" % [
			TapeChart.quantity(quote.bid_size), TapeChart.quantity(quote.ask_size),
			_quote_size_unit, receipt, TapeChart.time_text(quote.ts, true, true)]
		quote_value.tooltip_text = "%s\n%s" % [quote_value.text, quote_detail.tooltip_text]
	else:
		quote_value.text = "—"
		quote_detail.text = "等待有效报价" if mode != "replay" else "逐笔成交 CSV 无报价"
		quote_detail.tooltip_text = ""
		quote_value.tooltip_text = ""
	if current.is_empty():
		coverage_label.text = "等待数据"
		coverage_label.tooltip_text = ""
	else:
		var b: Dictionary = displayed.bounds()
		var spans_year: bool = Time.get_datetime_dict_from_unix_time(floori(b.start_ts / 1000.0)).year \
			!= Time.get_datetime_dict_from_unix_time(floori(b.end_ts / 1000.0)).year
		var range_text: String = "%s → %s UTC" % [TapeChart.time_text(b.start_ts, true, false, spans_year),
			TapeChart.time_text(b.end_ts, true, false, spans_year)]
		if sampled:
			range_text = "采样范围  " + range_text
		elif _history_info.get("truncated", false):
			range_text += "  ·  历史已截取"
		elif _history_info.get("ok", true) == false:
			range_text += "  ·  历史未补全"
		if _gap_issue and not sampled:
			range_text += "  ·  补采有缺口"
		coverage_label.text = range_text
		coverage_label.tooltip_text = range_text


func _paint_observed_trend(trend: Dictionary) -> void:
	if _showing_http_sample():
		trend_value.add_theme_color_override("font_color", AMBER)
		trend_value.text = "HTTPS 采样"
		trend_detail.text = "成交可能延迟或缺失。预测暂停。"
		trend_detail.tooltip_text = trend_detail.text
		return
	var direction: String = trend.get("direction", "insufficient")
	var tone: Color = BUY if direction == "up" else (SELL if direction == "down" else TEXT)
	trend_value.add_theme_color_override("font_color", tone)
	trend_value.text = str(trend.get("label", "样本不足"))
	if _live_only:
		trend_value.text = "近 15 分钟  %s" % trend_value.text
	var seconds: int = int(trend.get("observed_seconds", 0))
	var reason: String = str(trend.get("reason", "等待逐笔成交"))
	if direction == "insufficient":
		trend_detail.text = reason
	else:
		trend_detail.text = "%d分%02d秒 · %+.2f%%" % [seconds / 60.0, seconds % 60, trend.change_pct]
		if not chart.following:
			trend_detail.text += " · 历史"
	trend_detail.tooltip_text = "%s · %s" % [trend_detail.text, reason] if direction != "insufficient" else reason
