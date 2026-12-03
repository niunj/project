extends Node2D
## Playable map preview. The player stays near the local origin while tiles keep global addresses.

const Profiles = preload("res://terrain/planet_profiles.gd")
const Catalog = Profiles.Catalog
const Terrain = preload("res://terrain/terrain_generator.gd")
const Stream = preload("res://terrain/terrain_stream.gd")
const GUIDE := "res://animation/motion_gallery.tscn"
const MECH := preload("res://assets/mech-atlas.png")
const WORLD_SELECTION := &"explore_planet"
const REBASE_PIXELS := Terrain.CHUNK_PIXELS * 4
const INK := Color("edf7fa")
const MUTED := Color("abd0d9")

@export_range(0, 8) var initial_planet := 0

var _world := Stream.new()
var _player := Node2D.new()
var _mech := Sprite2D.new()
var _camera := Camera2D.new()
var _empire_bar := HBoxContainer.new()
var _planet_bar := HBoxContainer.new()
var _title := Label.new()
var _subtitle := Label.new()
var _coordinates := Label.new()
var _seed_field := LineEdit.new()
var _planet := 0
var _hover_time := 0.0
var _zoom := 1.0


func _ready() -> void:
	texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	add_child(_world)
	_build_player()
	_build_hud()
	var tree := get_tree()
	var requested := int(tree.get_meta(WORLD_SELECTION, initial_planet))
	tree.remove_meta(WORLD_SELECTION)
	select_planet(clampi(requested, 0, Profiles.WORLDS.size() - 1))


func select_planet(index: int) -> void:
	_set_planet(index, Profiles.WORLDS[index].seed)


func _set_planet(index: int, world_seed: int) -> void:
	_planet = index
	_world.reset(index, world_seed)
	_title.text = Profiles.planet_name(index)
	_title.add_theme_color_override("font_color", Profiles.accent(index))
	_subtitle.text = "%s  ·  %s  ·  矿点 %s" % [
		Catalog.FACTIONS[Profiles.faction(index)], Profiles.WORLDS[index].terrain, Profiles.WORLDS[index].ore_name,
	]
	_seed_field.text = str(world_seed)
	_refresh_planet_buttons()
	_return_to_landing()


func _return_to_landing() -> void:
	_world.shift_origin(-_world.origin_chunk)
	var landing := _world.generator.station_tile(Vector2i.ZERO)
	_player.position = (Vector2(landing) + Vector2(0.5, 2.55)) * Terrain.TILE_PIXELS
	_camera.force_update_scroll()
	_update_stream()


func _physics_process(delta: float) -> void:
	var heading := Vector2.ZERO
	if not _seed_field.has_focus():
		heading.x = float(Input.is_physical_key_pressed(KEY_D) or Input.is_physical_key_pressed(KEY_RIGHT)) \
			- float(Input.is_physical_key_pressed(KEY_A) or Input.is_physical_key_pressed(KEY_LEFT))
		heading.y = float(Input.is_physical_key_pressed(KEY_S) or Input.is_physical_key_pressed(KEY_DOWN)) \
			- float(Input.is_physical_key_pressed(KEY_W) or Input.is_physical_key_pressed(KEY_UP))
	var speed := 468.0 if Input.is_physical_key_pressed(KEY_SHIFT) else 216.0
	if heading != Vector2.ZERO:
		_move(heading.normalized() * speed * delta)
	_rebase_if_needed()
	_hover_time += delta
	_mech.position.y = -24.0 + roundf(sin(_hover_time * 7.0) * 2.0)
	_player.queue_redraw()
	_update_stream()


func _move(offset: Vector2) -> void:
	_player.position += offset
	if not is_zero_approx(offset.x):
		_mech.flip_h = offset.x < 0.0


func _rebase_if_needed() -> void:
	if maxf(absf(_player.position.x), absf(_player.position.y)) < REBASE_PIXELS:
		return
	var delta := Terrain.tile_to_chunk(Terrain.pixel_to_tile(_player.position))
	_player.position -= Vector2(delta) * Terrain.CHUNK_PIXELS
	_world.shift_origin(delta)
	_camera.force_update_scroll()


func _update_stream() -> void:
	var world_size := get_viewport_rect().size / _zoom
	_world.follow(_player.position + _camera.offset, world_size)
	var tile := _world.local_to_world_tile(_player.position)
	var chunk := Terrain.tile_to_chunk(tile)
	_coordinates.text = "坐标 %d, %d  ·  区块 %d, %d  ·  已载入 %d" % [
		tile.x, tile.y, chunk.x, chunk.y, _world.resident_count(),
	]


func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventMouseButton and event.pressed:
		if event.button_index == MOUSE_BUTTON_WHEEL_UP or event.button_index == MOUSE_BUTTON_WHEEL_DOWN:
			var change := 0.14 if event.button_index == MOUSE_BUTTON_WHEEL_UP else -0.14
			_zoom = clampf(_zoom + change, 0.72, 1.56)
			_camera.zoom = Vector2.ONE * _zoom
			_update_stream()
			get_viewport().set_input_as_handled()


func _build_player() -> void:
	_player.z_index = 2
	add_child(_player)
	_player.draw.connect(func() -> void:
		_player.draw_circle(Vector2.ZERO, 15.0, Color(0.01, 0.05, 0.08, 0.47))
		_player.draw_arc(Vector2.ZERO, 15.0, 0.0, TAU, 16, Color(0.47, 0.96, 0.91, 0.68), 1.0)
		var flicker := 2.0 + roundf(absf(sin(_hover_time * 20.0)) * 4.0)
		for side in [-7.0, 7.0]:
			_player.draw_rect(Rect2(side - 1, -9, 3, flicker), Color("64e4e6b5"))
	)
	var art := AtlasTexture.new()
	art.atlas = MECH
	art.region = Rect2(106, 182, 542, 422)
	art.filter_clip = true
	_mech.texture = art
	_mech.scale = Vector2.ONE * 0.102
	_mech.position.y = -22.0
	_player.add_child(_mech)
	_camera.offset = Vector2(0, -26)
	_player.add_child(_camera)
	_camera.make_current()


func _build_hud() -> void:
	var overlay := CanvasLayer.new()
	add_child(overlay)
	var ui := Control.new()
	ui.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	ui.mouse_filter = Control.MOUSE_FILTER_IGNORE
	overlay.add_child(ui)

	var skin := Theme.new()
	skin.default_font = preload("res://assets/fonts/NotoSansCJKsc-Regular.otf")
	skin.default_font_size = 14
	skin.set_stylebox("panel", "PanelContainer", _plate(Color("0c1a26e9"), Color("496372")))
	skin.set_stylebox("normal", "Button", _plate(Color("1d3042"), Color("426075")))
	skin.set_stylebox("hover", "Button", _plate(Color("2e4a5b"), Color("90d9dc")))
	skin.set_stylebox("pressed", "Button", _plate(Color("345661"), Color("81d9da")))
	skin.set_stylebox("focus", "Button", _plate(Color.TRANSPARENT, Color("b3f5f2")))
	skin.set_stylebox("normal", "LineEdit", _plate(Color("101c2b"), Color("426075")))
	ui.theme = skin

	var top := _hud_strip(ui, false)
	var stack := VBoxContainer.new()
	stack.add_theme_constant_override("separation", 6)
	top.add_child(stack)
	var title_row := HBoxContainer.new()
	title_row.add_theme_constant_override("separation", 8)
	stack.add_child(title_row)
	_title.add_theme_font_size_override("font_size", 25)
	title_row.add_child(_title)
	var gap := Control.new()
	gap.custom_minimum_size.x = 10.0
	title_row.add_child(gap)
	_subtitle.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_subtitle.add_theme_color_override("font_color", INK)
	title_row.add_child(_subtitle)
	var grid := _button(title_row, "区块边线", 82, true)
	grid.toggled.connect(_world.set_chunk_grid)
	_button(title_row, "回到落点", 82).pressed.connect(_return_to_landing)
	_button(title_row, "资产图鉴", 82).pressed.connect(_return_to_guide)

	var choices := HBoxContainer.new()
	choices.add_theme_constant_override("separation", 7)
	stack.add_child(choices)
	_text(choices, "帝国", MUTED)
	_empire_bar.add_theme_constant_override("separation", 5)
	choices.add_child(_empire_bar)
	choices.add_child(VSeparator.new())
	_text(choices, "星球", MUTED)
	_planet_bar.add_theme_constant_override("separation", 5)
	choices.add_child(_planet_bar)
	var spacer := Control.new()
	spacer.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	choices.add_child(spacer)
	_text(choices, "种子", MUTED)
	_seed_field.custom_minimum_size.x = 88
	_seed_field.max_length = 11
	_seed_field.tooltip_text = "输入整数种子以重建当前地形"
	_seed_field.text_submitted.connect(func(_value: String) -> void: _apply_seed())
	choices.add_child(_seed_field)
	_button(choices, "生成", 52).pressed.connect(_apply_seed)

	var bottom := _hud_strip(ui, true)
	var status := HBoxContainer.new()
	bottom.add_child(status)
	var hint := _text(status, "WASD / 方向键悬浮移动  ·  Shift 加速  ·  滚轮缩放", MUTED)
	hint.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_coordinates.add_theme_color_override("font_color", INK)
	status.add_child(_coordinates)


func _refresh_planet_buttons() -> void:
	for bar in [_empire_bar, _planet_bar]:
		for child in bar.get_children():
			bar.remove_child(child)
			child.queue_free()
	var faction := Profiles.faction(_planet)
	for first in [0, 3, 6]:
		var empire := Profiles.faction(first)
		var button := _button(_empire_bar, Catalog.FACTIONS[empire], 87, true)
		button.set_pressed_no_signal(faction == empire)
		button.pressed.connect(_choose_planet.bind(first))
	for index in Profiles.WORLDS.size():
		if Profiles.faction(index) != faction:
			continue
		var button := _button(_planet_bar, Profiles.planet_name(index), 70, true)
		button.set_pressed_no_signal(index == _planet)
		button.pressed.connect(_choose_planet.bind(index))


func _choose_planet(index: int) -> void:
	if index == _planet:
		_refresh_planet_buttons()
	else:
		select_planet(index)


func _apply_seed() -> void:
	var input := _seed_field.text.strip_edges()
	if not input.is_valid_int():
		_seed_field.text = str(_world.generator.seed)
		return
	_seed_field.release_focus()
	_set_planet(_planet, clampi(input.to_int(), -1000000000, 1000000000))


func _return_to_guide() -> void:
	get_tree().change_scene_to_file(GUIDE)


func _hud_strip(ui: Control, bottom: bool) -> PanelContainer:
	var strip := PanelContainer.new()
	strip.mouse_filter = Control.MOUSE_FILTER_PASS
	ui.add_child(strip)
	strip.set_anchors_and_offsets_preset(Control.PRESET_BOTTOM_WIDE if bottom else Control.PRESET_TOP_WIDE)
	strip.offset_left = 16
	strip.offset_right = -16
	strip.offset_top = -47 if bottom else 13
	strip.offset_bottom = -12 if bottom else 96
	return strip


func _button(row: HBoxContainer, caption: String, width: float, toggle: bool = false) -> Button:
	var button := Button.new()
	button.text = caption
	button.custom_minimum_size = Vector2(width, 29)
	button.toggle_mode = toggle
	button.mouse_default_cursor_shape = Control.CURSOR_POINTING_HAND
	row.add_child(button)
	return button


func _text(row: HBoxContainer, caption: String, color: Color) -> Label:
	var label := Label.new()
	label.text = caption
	label.add_theme_color_override("font_color", color)
	row.add_child(label)
	return label


func _plate(fill: Color, border: Color) -> StyleBoxFlat:
	var result := StyleBoxFlat.new()
	result.bg_color = fill
	result.border_color = border
	result.set_border_width_all(1)
	result.set_corner_radius_all(4)
	result.content_margin_left = 8
	result.content_margin_right = 8
	result.content_margin_top = 4
	result.content_margin_bottom = 4
	return result
