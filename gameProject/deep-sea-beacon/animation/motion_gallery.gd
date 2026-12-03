extends Control

const Catalog = preload("res://animation/world_asset_catalog.gd")
const Descriptions = preload("res://animation/asset_descriptions.gd")
const AssetScene = preload("res://animation/world_asset.tscn")
const BackdropScene = preload("res://animation/world_backdrop.tscn")

const TABS := {
	"地图": ["port", "mine", "crimson_nest", "moss_valley"],
	"矿石": ["ore_t1", "ore_t2", "ore_t3", "ore_t4", "ore_studies", "brood_materials"],
	"机体": ["mechs", "mech_actions", "mech_v1", "mech_studies", "crimson_units", "moss_units", "brood_troops"],
	"道具": ["protection", "maintenance", "exploration", "survival", "brood_gear"],
	"星球": ["planets", "planet_studies", "brood_planets"],
	"飞船": ["brood_ships"],
	"建筑": ["brood_buildings"],
	"特效": ["brood_effects"],
	"徽记": ["empires", "broods"],
}
const SITES := {
	"port": {
		"title": "轨道净化港", "motion": "净化光幕、航标追灯、穿梭艇", "action": "启动净化光幕",
		"site": 0, "faction": Catalog.Faction.AZURE,
	},
	"mine": {
		"title": "机械矿区", "motion": "钻机导光、作业火花、传送信号", "action": "启动采矿设备",
		"site": 1, "faction": Catalog.Faction.FOUNDRY,
	},
	"crimson_nest": {
		"title": "赤巢巢城", "motion": "孢光飘散、巢门脉动", "action": "唤醒巢门",
		"site": 2, "faction": Catalog.Faction.CRIMSON,
	},
	"moss_valley": {
		"title": "绿络脉谷", "motion": "孢蕨传讯、脉池微光", "action": "触发支巢脉动",
		"site": 3, "faction": Catalog.Faction.MOSS,
	},
}
const STATE_FILE := "user://world_asset_gallery.cfg"
const INK := Color("e6f3f7")
const MUTED := Color("a2b9c8")
const ACCENT := Color("7de9e4")
const CARD := Color("111f2a")
const EDGE := Color("29404f")
const GRID_AREA := Rect2(28, 210, 550, 290)
const DETAILS_AREA := Rect2(590, 210, 342, 314)

var _race_filters := Control.new()
var _faction_filters := Control.new()
var _tabs := Control.new()
var _subnav := Control.new()
var _grid := Control.new()
var _details := Control.new()
var _search := LineEdit.new()
var _results := ItemList.new()
var _no_results := Label.new()
var _search_panel := Panel.new()
var _race_buttons: Array[Button] = []
var _pause: Button
var _trigger: Button
var _hero: Node2D
var _previews: Array[Node2D] = []
var _cards: Array[Button] = []
var _visible_indices: Array[int] = []
var _collection := ""
var _selected := 0
var _race := Catalog.Race.ALL
var _faction := Catalog.Faction.ALL
var _playing := true


func _ready() -> void:
	var ui_theme := Theme.new()
	ui_theme.default_font = preload("res://assets/fonts/NotoSansCJKsc-Regular.otf")
	ui_theme.default_font_size = 15
	theme = ui_theme
	_box(self, Rect2(0, 0, 960, 540), Color("0a131c"), Color.TRANSPARENT)
	_box(self, Rect2(28, 21, 3, 33), ACCENT, Color.TRANSPARENT)
	_label(self, "断轨信标", Rect2(42, 18, 210, 38), 27, INK)
	_label(self, "资产图鉴", Rect2(166, 25, 190, 27), 16, MUTED)
	_button(self, "战斗动画", Rect2(326, 25, 117, 32)).pressed.connect(
		func() -> void: get_tree().change_scene_to_file("res://animation/combat_gallery.tscn")
	)
	_button(self, "星球地图", Rect2(455, 25, 117, 32)).pressed.connect(_enter_planet.bind(0))
	_pause = _button(self, "暂停动作", Rect2(816, 25, 116, 32))
	_pause.pressed.connect(_toggle_playing)
	for layer in [_race_filters, _faction_filters, _tabs, _subnav, _grid, _details]:
		layer.mouse_filter = Control.MOUSE_FILTER_IGNORE
		add_child(layer)
	_box(self, Rect2(28, 64, 904, 1), EDGE, Color.TRANSPARENT)
	_box(self, Rect2(28, 135, 904, 1), EDGE, Color.TRANSPARENT)
	_label(self, "种族", Rect2(28, 68, 63, 27), 14, MUTED)
	_label(self, "国别", Rect2(28, 102, 63, 27), 14, MUTED)
	_label(self, "类别", Rect2(28, 140, 63, 28), 14, MUTED)
	_label(self, "分组", Rect2(28, 175, 63, 27), 14, MUTED)
	_setup_search()
	var settings := ConfigFile.new()
	settings.load(STATE_FILE)
	_race = clampi(int(settings.get_value("selection", "race", Catalog.Race.ALL)), 0, Catalog.RACES.size() - 1)
	_faction = clampi(int(settings.get_value("selection", "faction", Catalog.Faction.ALL)), 0, Catalog.FACTIONS.size() - 1)
	_setup_filters()
	_select_available(str(settings.get_value("selection", "collection", "ore_t4")),
		int(settings.get_value("selection", "index", 0)))


func select_collection(id: String, index: int = 0) -> void:
	if not Catalog.COLLECTIONS.has(id) and not SITES.has(id):
		return
	var visible_indices := _indices_for(id)
	if visible_indices.is_empty():
		return
	_close_search()
	_collection = id
	_visible_indices = visible_indices
	_selected = 0
	_previews.clear()
	_cards.clear()
	_hero = null
	_trigger = null
	for layer in [_tabs, _subnav, _grid, _details]:
		_clear(layer)
	var tab_index := 0
	var sub_keys: Array
	for title: String in TABS:
		var keys := _available_groups(TABS[title])
		var is_current := id in keys
		if is_current:
			sub_keys = keys
		var tab_label := title
		if _race == Catalog.Race.INSECT:
			if title == "机体":
				tab_label = "生物"
			elif title == "矿石":
				tab_label = "材料"
		var button := _button(_tabs, tab_label, Rect2(92 + tab_index * 91, 140, 81, 28), is_current)
		button.disabled = keys.is_empty()
		if not keys.is_empty():
			button.pressed.connect(select_collection.bind(keys[0]))
		tab_index += 1
	var cursor := 92.0
	for key: String in sub_keys:
		var title: String = SITES[key].title if SITES.has(key) else Catalog.COLLECTIONS[key].title
		var width := maxf(92.0, title.length() * 15 + 22.0)
		var button := _button(_subnav, title, Rect2(cursor, 175, width, 27), key == id)
		button.pressed.connect(select_collection.bind(key))
		cursor += width + 8.0
	if SITES.has(id):
		_show_backdrop()
		_remember_selection()
	else:
		_show_grid()
		select_asset(index if index in _visible_indices else _visible_indices[0])


func select_asset(index: int) -> void:
	if SITES.has(_collection) or index not in _visible_indices:
		return
	_selected = index
	for card in _cards.size():
		_style_button(_cards[card], _visible_indices[card] == index, true)
	_clear(_details)
	_trigger = null
	var pack: Dictionary = Catalog.COLLECTIONS[_collection]
	var item: Array = pack.items[index]
	_detail_header(item[0], pack.title)
	if _collection == "planets":
		_button(_details, "探索地表", Rect2(806, 219, 110, 30), true).pressed.connect(_enter_planet.bind(index))
	_box(_details, Rect2(606, 273, 140, 83), Color("0a1620"), EDGE)
	_hero = _spawn(_details, index, Vector2(676, 314), Vector2(104, 71))
	_label(_details, Catalog.MOTION_LABELS[item[1]], Rect2(758, 270, 158, 24), 13, MUTED)
	if item[1] != Catalog.Motion.STILL:
		var verb := "播放技能" if item[1] == Catalog.Motion.MECH_ACTION else "触发一次"
		_trigger = _button(_details, verb, Rect2(758, 296, 158, 27), true)
		_trigger.disabled = not _playing
		_trigger.pressed.connect(trigger_selected)
	_source_link(Catalog.item_source(_collection, index), Rect2(758, 328, 158, 27))
	_show_introduction(item[0], Rect2(606, 368, 310, 150))
	_remember_selection()


func trigger_selected() -> void:
	if not _playing or not is_instance_valid(_trigger):
		return
	if is_instance_valid(_hero):
		_hero.activate()
	var slot := _visible_indices.find(_selected)
	if slot >= 0 and slot < _previews.size():
		_previews[slot].activate()


func _enter_planet(index: int) -> void:
	var tree := get_tree()
	tree.set_meta(&"explore_planet", index)
	var result := tree.change_scene_to_file("res://terrain/planet_explorer.tscn")
	if result != OK:
		tree.remove_meta(&"explore_planet")
		push_error("Could not open planet map: " + error_string(result))


func _show_grid() -> void:
	var pack: Dictionary = Catalog.COLLECTIONS[_collection]
	var columns := mini(pack.columns, _visible_indices.size())
	var rows := ceili(float(_visible_indices.size()) / columns)
	var cell_width := (GRID_AREA.size.x - (columns - 1) * 8.0) / columns
	var cell_height := (GRID_AREA.size.y - (rows - 1) * 8.0) / rows
	for slot in _visible_indices.size():
		var index := _visible_indices[slot]
		var grid_pos := Vector2(slot % columns, floori(float(slot) / columns))
		var card_pos := GRID_AREA.position + grid_pos * Vector2(cell_width + 8, cell_height + 8)
		var card := _button(_grid, "", Rect2(card_pos, Vector2(cell_width, cell_height)), false, true)
		card.tooltip_text = Catalog.MOTION_LABELS[pack.items[index][1]]
		card.pressed.connect(select_asset.bind(index))
		_cards.append(card)
		var art_bounds := Vector2(minf(cell_width * 0.65, 154.0), minf(cell_height - 33, 116.0))
		var sprite := _spawn(card, index, Vector2(cell_width / 2.0, (cell_height - 26.0) / 2.0), art_bounds)
		_previews.append(sprite)
		var name_box := Rect2(4, cell_height - 29, cell_width - 8, 24)
		var label := _label(card, pack.items[index][0], name_box, 14, INK)
		label.horizontal_alignment = HORIZONTAL_ALIGNMENT_CENTER
	_label(_grid, "点选素材查看介绍", Rect2(28, 503, 320, 23), 13, MUTED)
	var count := _label(_grid, "%d 件" % _visible_indices.size(), Rect2(524, 503, 54, 23), 13, MUTED)
	count.horizontal_alignment = HORIZONTAL_ALIGNMENT_RIGHT


func _show_backdrop() -> void:
	var site: Dictionary = SITES[_collection]
	_box(_grid, Rect2(GRID_AREA.position, Vector2(GRID_AREA.size.x, 310)), CARD, EDGE)
	_hero = BackdropScene.instantiate()
	_hero.site = site.site
	_hero.bounds = Vector2(548, 308.25)
	_hero.autoplay = _playing
	_hero.position = GRID_AREA.position + Vector2.ONE
	_grid.add_child(_hero)
	_detail_header(site.title, "地图")
	_label(_details, site.motion, Rect2(606, 277, 310, 27), 14, MUTED)
	_trigger = _button(_details, site.action, Rect2(606, 311, 150, 30), true)
	_trigger.disabled = not _playing
	_trigger.pressed.connect(trigger_selected)
	_source_link(_hero.source_path(), Rect2(766, 311, 150, 30))
	_show_introduction(site.title, Rect2(606, 358, 310, 157))


func _detail_header(title: String, group: String) -> void:
	_box(_details, DETAILS_AREA, Color("0f1e2a"), EDGE)
	_label(_details, title, Rect2(606, 218, 310, 33), 23, INK)
	var faction := _item_faction(_collection, _selected)
	var subtitle := "%s  ·  %s" % [group, Catalog.FACTIONS[faction]]
	_label(_details, subtitle, Rect2(606, 248, 310, 22), 13, ACCENT)


func _show_introduction(title: String, area: Rect2) -> void:
	_box(_details, Rect2(area.position - Vector2(0, 6), Vector2(area.size.x, 1)), EDGE, Color.TRANSPARENT)
	var scroll := ScrollContainer.new()
	scroll.position = area.position
	scroll.size = area.size
	scroll.horizontal_scroll_mode = ScrollContainer.SCROLL_MODE_DISABLED
	_details.add_child(scroll)
	var body := VBoxContainer.new()
	body.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	body.add_theme_constant_override("separation", 3)
	scroll.add_child(body)
	var entry: Array = Descriptions.ENTRIES.get(title, ["待补充", "待补充"])
	_intro_section(body, "资产描述", entry[0])
	_intro_section(body, "玩法用途", entry[1])


func _intro_section(parent: VBoxContainer, heading: String, description: String) -> void:
	_label(parent, heading, Rect2(), 13, ACCENT)
	var label := _label(parent, description, Rect2(), 14, INK)
	label.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	label.add_theme_constant_override("line_spacing", 2)


func _spawn(parent: Control, index: int, center: Vector2, art_bounds: Vector2) -> Node2D:
	var preview := AssetScene.instantiate()
	preview.collection = _collection
	preview.asset_index = index
	preview.bounds = art_bounds
	preview.position = center
	preview.phase_offset = index * 0.31
	preview.autoplay = _playing
	parent.add_child(preview)
	return preview


func _toggle_playing() -> void:
	_playing = not _playing
	_pause.text = "暂停动作" if _playing else "继续播放"
	for preview in _previews:
		preview.set_playing(_playing)
	if is_instance_valid(_hero):
		_hero.set_playing(_playing)
	if is_instance_valid(_trigger):
		_trigger.disabled = not _playing


func _source_link(path: String, area: Rect2) -> void:
	var button := _button(_details, "复制原图路径", area)
	button.tooltip_text = path
	button.pressed.connect(func() -> void:
		DisplayServer.clipboard_set(path)
		button.text = "已复制"
	)


func _remember_selection() -> void:
	var settings := ConfigFile.new()
	settings.set_value("selection", "collection", _collection)
	settings.set_value("selection", "index", _selected)
	settings.set_value("selection", "race", _race)
	settings.set_value("selection", "faction", _faction)
	var error := settings.save(STATE_FILE)
	if error != OK:
		push_warning("Could not save the asset gallery selection: %s" % error_string(error))


func _setup_filters() -> void:
	for id in Catalog.RACES.size():
		var button := _button(_race_filters, Catalog.RACES[id], Rect2(92 + id * 118, 68, 112, 28))
		button.toggle_mode = true
		button.pressed.connect(func() -> void: select_scope(id, _faction))
		_race_buttons.append(button)
	_refresh_filter_buttons()


func select_scope(race: int, faction: int = Catalog.Faction.ALL) -> void:
	_race = race
	_faction = faction
	_refresh_filter_buttons()
	_select_available(_collection, _selected)


func _refresh_filter_buttons() -> void:
	for id in _race_buttons.size():
		_race_buttons[id].set_pressed_no_signal(id == _race)
		_style_button(_race_buttons[id], id == _race, false)

	if _faction != Catalog.Faction.ALL and _race != Catalog.Race.ALL and Catalog.RACE_BY_FACTION[_faction] != _race:
		_faction = Catalog.Faction.ALL
	_clear(_faction_filters)
	var slot := 0
	for id in Catalog.FACTIONS.size():
		if id != Catalog.Faction.ALL and _race != Catalog.Race.ALL and Catalog.RACE_BY_FACTION[id] != _race:
			continue
		var button := _button(_faction_filters, Catalog.FACTIONS[id], Rect2(92 + slot * 118, 102, 112, 28), id == _faction)
		button.toggle_mode = true
		button.set_pressed_no_signal(id == _faction)
		button.pressed.connect(func() -> void: select_scope(_race, id))
		slot += 1


func _select_available(preferred: String, index: int) -> void:
	if not _indices_for(preferred).is_empty():
		select_collection(preferred, index)
		return
	for groups: Array in TABS.values():
		var available := _available_groups(groups)
		if not available.is_empty():
			select_collection(available[0])
			return


func _available_groups(groups: Array) -> Array[String]:
	var available: Array[String] = []
	for group: String in groups:
		if not _indices_for(group).is_empty():
			available.append(group)
	return available


func _indices_for(key: String) -> Array[int]:
	var indices: Array[int] = []
	if SITES.has(key):
		if _in_scope(_item_faction(key, 0)):
			indices.append(0)
	elif Catalog.COLLECTIONS.has(key):
		for index in Catalog.COLLECTIONS[key].items.size():
			if _in_scope(_item_faction(key, index)):
				indices.append(index)
	return indices


func _item_faction(key: String, index: int) -> int:
	return SITES[key].faction if SITES.has(key) else Catalog.item_faction(key, index)


func _in_scope(faction: int) -> bool:
	if _race != Catalog.Race.ALL and Catalog.RACE_BY_FACTION[faction] != _race:
		return false
	return _faction == Catalog.Faction.ALL or _faction == faction


func _setup_search() -> void:
	_search.placeholder_text = "搜索全库素材名称"
	_search.position = Vector2(584, 25)
	_search.size = Vector2(220, 32)
	_search.add_theme_color_override("font_color", INK)
	_search.add_theme_color_override("font_placeholder_color", MUTED)
	var field_style := _plate(CARD, EDGE)
	field_style.content_margin_left = 10.0
	field_style.content_margin_right = 10.0
	_search.add_theme_stylebox_override("normal", field_style)
	_search.add_theme_stylebox_override("focus", _plate(Color.TRANSPARENT, ACCENT))
	_search.clear_button_enabled = true
	_search.text_changed.connect(_update_search)
	_search.text_submitted.connect(func(_value: String) -> void: _open_search_result(0))
	add_child(_search)

	_search_panel.position = Vector2(520, 64)
	_search_panel.size = Vector2(412, 230)
	_search_panel.add_theme_stylebox_override("panel", _plate(Color("0f1e2a"), ACCENT))
	_search_panel.hide()
	add_child(_search_panel)

	_results.position = Vector2(6, 6)
	_results.size = Vector2(400, 218)
	_results.add_theme_constant_override("v_separation", 8)
	_results.add_theme_constant_override("line_separation", 4)
	_results.add_theme_stylebox_override("panel", _plate(CARD, EDGE))
	_results.add_theme_color_override("font_color", INK)
	_results.item_clicked.connect(func(index: int, _at: Vector2, mouse: int) -> void:
		if mouse == MOUSE_BUTTON_LEFT:
			_open_search_result(index)
	)
	_results.item_activated.connect(_open_search_result)
	_search_panel.add_child(_results)
	_no_results.text = "未找到素材"
	_no_results.position = Vector2(18, 14)
	_no_results.add_theme_color_override("font_color", MUTED)
	_search_panel.add_child(_no_results)


func _update_search(text: String) -> void:
	var query := text.strip_edges().to_lower()
	_results.clear()
	if query.is_empty():
		_search_panel.hide()
		return
	for key: String in Catalog.COLLECTIONS:
		var pack: Dictionary = Catalog.COLLECTIONS[key]
		for index in pack.items.size():
			var title: String = pack.items[index][0]
			if title.to_lower().contains(query):
				_add_search_result(title, pack.title, key, index)
	for key: String in SITES:
		var title: String = SITES[key].title
		if title.to_lower().contains(query):
			_add_search_result(title, "地图", key, 0)
	_no_results.visible = _results.item_count == 0
	_results.visible = not _no_results.visible
	var height := clampf(_results.item_count * 30.0 + 12.0, 52.0, 218.0)
	_results.size.y = height
	_search_panel.size.y = height + 12.0
	_search_panel.show()


func _add_search_result(title: String, group: String, key: String, index: int) -> void:
	var faction := _item_faction(key, index)
	var row := _results.add_item("%s  ·  %s  ·  %s" % [title, group, Catalog.FACTIONS[faction]])
	_results.set_item_metadata(row, [key, index])


func _open_search_result(row: int) -> void:
	if not _search_panel.visible or row < 0 or row >= _results.item_count:
		return
	var target: Array = _results.get_item_metadata(row)
	var faction := _item_faction(target[0], target[1])
	if not _in_scope(faction):
		_race = Catalog.RACE_BY_FACTION[faction]
		_faction = faction
		_refresh_filter_buttons()
	select_collection(target[0], target[1])


func _close_search() -> void:
	_search.clear()
	_search.release_focus()
	_search_panel.hide()


func _clear(layer: Control) -> void:
	for child in layer.get_children():
		layer.remove_child(child)
		child.queue_free()


func _label(parent: Control, caption: String, box: Rect2, font_size: int, color: Color) -> Label:
	var label := Label.new()
	label.text = caption
	label.position = box.position
	label.size = box.size
	label.vertical_alignment = VERTICAL_ALIGNMENT_CENTER
	label.add_theme_color_override("font_color", color)
	label.add_theme_font_size_override("font_size", font_size)
	label.mouse_filter = Control.MOUSE_FILTER_IGNORE
	parent.add_child(label)
	return label


func _box(parent: Control, box: Rect2, fill: Color, border: Color) -> void:
	var panel := Panel.new()
	panel.position = box.position
	panel.size = box.size
	panel.mouse_filter = Control.MOUSE_FILTER_IGNORE
	panel.add_theme_stylebox_override("panel", _plate(fill, border))
	parent.add_child(panel)


func _button(parent: Control, caption: String, box: Rect2, selected: bool = false, card: bool = false) -> Button:
	var button := Button.new()
	button.text = caption
	button.position = box.position
	button.size = box.size
	button.mouse_default_cursor_shape = Control.CURSOR_POINTING_HAND
	_style_button(button, selected, card)
	parent.add_child(button)
	return button


func _style_button(button: Button, selected: bool, card: bool) -> void:
	var fill := Color("17323e") if selected else CARD
	var edge := Color("52a9aa") if selected else EDGE
	button.add_theme_color_override("font_color", ACCENT if selected else INK)
	button.add_theme_color_override("font_hover_color", INK)
	button.add_theme_color_override("font_pressed_color", ACCENT)
	button.add_theme_stylebox_override("normal", _plate(fill, edge))
	button.add_theme_stylebox_override("hover", _plate(fill.lightened(0.08), ACCENT))
	button.add_theme_stylebox_override("pressed", _plate(fill.lightened(0.12), ACCENT))
	button.add_theme_stylebox_override("disabled", _plate(CARD, EDGE))
	button.add_theme_stylebox_override("focus", _plate(Color.TRANSPARENT, ACCENT, 2))
	button.clip_contents = card


func _plate(fill: Color, line: Color, width: int = 1) -> StyleBoxFlat:
	var style := StyleBoxFlat.new()
	style.bg_color = fill
	style.border_color = line
	style.set_border_width_all(width)
	style.set_corner_radius_all(3)
	return style
