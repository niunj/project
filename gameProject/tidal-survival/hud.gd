extends CanvasLayer

signal restart_requested

const FONT = preload("res://assets/NotoSansCJKsc-Regular.otf")
const INK := Color("f4ead5")
const MUTED := Color("b3c3b2")
const GOLD := Color("f4ce86")
const JADE := Color("80dfc3")
const ROSE := Color("f39b8c")

class MapView extends Control:
	var atlas: Texture2D
	var player := Vector2.ZERO
	var camp := Vector2.ZERO
	var altar := Vector2.ZERO
	var resources := PackedVector2Array()
	var threats := PackedVector2Array()
	var path_color := Color("f4cd91")

	func _draw() -> void:
		if atlas == null:
			return
		draw_texture_rect(atlas, Rect2(Vector2.ZERO, size), false)
		for item in resources:
			draw_circle(item * size, 2.0, Color("85f6cf"), true, -1.0, true)
		for item in threats:
			draw_circle(item * size, 1.9, Color("f47771"), true, -1.0, true)
		draw_circle(camp * size, 4.1, Color("e5a85c"), false, 1.4, true)
		draw_circle(altar * size, 4.6, path_color, false, 1.5, true)
		draw_circle(player * size, 4.0, Color("142b2c"), true, -1.0, true)
		draw_circle(player * size, 2.7, Color("fff8da"), true, -1.0, true)
		draw_rect(Rect2(Vector2.ZERO, size), Color("6c8274"), false, 1.0)


class Meter extends Control:
	var fill := Color.WHITE
	var max_value := 1.0
	var value := 1.0

	func _draw() -> void:
		draw_rect(Rect2(Vector2.ZERO, size), Color("405248"))
		var width := size.x * clampf(value / max_value, 0.0, 1.0)
		draw_rect(Rect2(Vector2.ZERO, Vector2(width, size.y)), fill)

var root: Control
var phase: Label
var clock: Label
var objective: Label
var notice: Label
var interaction: Label
var wallet: Label
var health_label: Label
var health: Meter
var dash: Label
var map_view: MapView
var boss_panel: Panel
var boss_health: Meter
var boss_label: Label
var result_cover: ColorRect
var result_title: Label
var result_note: Label
var pause_label: Label


func _ready() -> void:
	root = Control.new()
	root.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	root.mouse_filter = Control.MOUSE_FILTER_IGNORE
	var theme := Theme.new()
	theme.default_font = FONT
	theme.default_font_size = 16
	root.theme = theme
	add_child(root)

	var status := _panel(Vector2.ZERO, Vector2(24, 22), Vector2(300, 79), Color("152624e8"))
	_label(status, "潮汐遗迹", Vector2(15, 6), Vector2(265, 34), 23, INK)
	objective = _label(status, "", Vector2(16, 45), Vector2(266, 24), 13, MUTED)

	var time_panel := _panel(Vector2(0.5, 0), Vector2(-113, 22), Vector2(226, 68), Color("152624ed"))
	phase = _label(time_panel, "", Vector2(11, 5), Vector2(204, 23), 14, GOLD, HORIZONTAL_ALIGNMENT_CENTER)
	clock = _label(time_panel, "", Vector2(11, 28), Vector2(204, 32), 25, INK, HORIZONTAL_ALIGNMENT_CENTER)
	notice = _label(root, "", Vector2(-295, 101), Vector2(590, 27), 15, GOLD, HORIZONTAL_ALIGNMENT_CENTER, Vector2(0.5, 0))
	notice.add_theme_color_override("font_shadow_color", Color("111c20"))
	notice.add_theme_constant_override("shadow_offset_y", 2)

	var map_panel := _panel(Vector2(1, 0), Vector2(-219, 22), Vector2(195, 192), Color("152624e8"))
	_label(map_panel, "遗迹地图", Vector2(12, 5), Vector2(170, 24), 14, INK)
	map_view = MapView.new()
	map_view.position = Vector2(11, 35)
	map_view.size = Vector2(173, 136)
	map_view.mouse_filter = Control.MOUSE_FILTER_IGNORE
	map_view.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	map_panel.add_child(map_view)
	_label(map_panel, "金环 营灯　浅环 祭坛", Vector2(12, 171), Vector2(176, 17), 11, MUTED)

	var stats := _panel(Vector2(0, 1), Vector2(24, -112), Vector2(330, 88), Color("152624ec"))
	health_label = _label(stats, "", Vector2(14, 5), Vector2(302, 23), 15, INK)
	health = _bar(stats, Vector2(15, 32), Vector2(300, 8), Color("e78a72"))
	wallet = _label(stats, "", Vector2(14, 51), Vector2(302, 24), 14, GOLD)

	var keys := _panel(Vector2(1, 1), Vector2(-346, -93), Vector2(322, 69), Color("152624e1"))
	_label(keys, "WASD 移动　左键 / J 连击　空格 闪避", Vector2(13, 7), Vector2(301, 20), 13, INK)
	dash = _label(keys, "", Vector2(13, 36), Vector2(301, 20), 13, MUTED)

	interaction = _label(root, "", Vector2(-337, -119), Vector2(674, 26), 15, JADE, HORIZONTAL_ALIGNMENT_CENTER, Vector2(0.5, 1))
	interaction.add_theme_color_override("font_shadow_color", Color("121e1c"))
	interaction.add_theme_constant_override("shadow_offset_y", 2)

	boss_panel = _panel(Vector2(0.5, 1), Vector2(-204, -89), Vector2(408, 65), Color("292425ed"))
	boss_label = _label(boss_panel, "", Vector2(14, 5), Vector2(380, 26), 14, ROSE, HORIZONTAL_ALIGNMENT_CENTER)
	boss_health = _bar(boss_panel, Vector2(17, 38), Vector2(374, 8), Color("e57362"))
	boss_panel.hide()

	pause_label = _label(root, "已暂停　按 P 继续", Vector2(-200, -55), Vector2(400, 110), 28, INK, HORIZONTAL_ALIGNMENT_CENTER, Vector2(0.5, 0.5))
	pause_label.add_theme_color_override("font_shadow_color", Color("182122"))
	pause_label.add_theme_constant_override("shadow_offset_y", 2)
	pause_label.hide()
	_create_result()


func _create_result() -> void:
	result_cover = ColorRect.new()
	result_cover.color = Color("081a1cbd")
	result_cover.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	result_cover.mouse_filter = Control.MOUSE_FILTER_STOP
	root.add_child(result_cover)
	var box := Panel.new()
	_place(box, Vector2(0.5, 0.5), Vector2(-223, -112), Vector2(446, 224))
	box.add_theme_stylebox_override("panel", _style(Color("182b29"), 8, Color("6c8671")))
	result_cover.add_child(box)
	result_title = _label(box, "", Vector2(20, 30), Vector2(406, 48), 29, GOLD, HORIZONTAL_ALIGNMENT_CENTER)
	result_note = _label(box, "", Vector2(20, 92), Vector2(406, 33), 15, MUTED, HORIZONTAL_ALIGNMENT_CENTER)
	var restart := Button.new()
	restart.text = "重新挑战"
	restart.position = Vector2(150, 145)
	restart.size = Vector2(146, 39)
	restart.add_theme_stylebox_override("normal", _style(Color("325249"), 4))
	restart.add_theme_stylebox_override("hover", _style(Color("456b5e"), 4))
	restart.pressed.connect(func() -> void: restart_requested.emit())
	box.add_child(restart)
	result_cover.hide()


func finish(won: bool, survived: int) -> void:
	result_title.text = "关卡通过" if won else "探险结束"
	result_note.text = "潮闸守卫已击败 · 撑过 %d 个夜晚" % survived if won else "撑过 %d 个夜晚 · 营灯处可以强化" % survived
	result_cover.show()


func refresh(state: Dictionary) -> void:
	phase.text = "%s　·　第 %d 日" % [state.phase, state.day]
	phase.modulate = Color("bacaff") if state.night else Color.WHITE
	var seconds := int(ceilf(state.left))
	clock.text = "%02d:%02d" % [floori(seconds / 60.0), seconds % 60] if not state.boss else "首领战"
	objective.text = state.objective
	notice.text = state.notice
	interaction.text = state.interaction
	health_label.text = "生命　%d / %d" % [state.hp, state.max_hp]
	health.max_value = state.max_hp
	health.value = state.hp
	health.queue_redraw()
	wallet.text = "金币 %d　　材料 %d　　强化 %d 次" % [state.coins, state.materials, state.upgrades]
	dash.text = "闪避可用　·　P 暂停" if state.dash <= 0.0 else "闪避恢复中 %.1f 秒　·　P 暂停" % state.dash
	boss_panel.visible = state.boss
	if state.boss:
		boss_label.text = "潮闸守卫　%d / %d" % [state.boss_hp, state.boss_max_hp]
		boss_health.max_value = state.boss_max_hp
		boss_health.value = state.boss_hp
		boss_health.queue_redraw()


func sync_map(player: Vector2, camp: Vector2, altar: Vector2, resources: PackedVector2Array, threats: PackedVector2Array, unlocked: bool) -> void:
	map_view.player = player
	map_view.camp = camp
	map_view.altar = altar
	map_view.resources = resources
	map_view.threats = threats
	map_view.path_color = JADE if unlocked else GOLD
	map_view.queue_redraw()


func _bar(parent: Control, at: Vector2, size: Vector2, fill: Color) -> Meter:
	var bar := Meter.new()
	bar.position = at
	bar.size = size
	bar.fill = fill
	bar.mouse_filter = Control.MOUSE_FILTER_IGNORE
	parent.add_child(bar)
	return bar


func _panel(anchor: Vector2, at: Vector2, size: Vector2, color: Color) -> Panel:
	var panel := Panel.new()
	_place(panel, anchor, at, size)
	panel.mouse_filter = Control.MOUSE_FILTER_IGNORE
	panel.add_theme_stylebox_override("panel", _style(color, 6, Color("536c5d")))
	root.add_child(panel)
	return panel


func _label(parent: Control, words: String, at: Vector2, size: Vector2, font_size: int, color: Color, alignment := HORIZONTAL_ALIGNMENT_LEFT, anchor := Vector2.ZERO) -> Label:
	var label := Label.new()
	label.text = words
	label.horizontal_alignment = alignment
	label.vertical_alignment = VERTICAL_ALIGNMENT_CENTER
	label.add_theme_font_size_override("font_size", font_size)
	label.add_theme_color_override("font_color", color)
	label.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_place(label, anchor, at, size)
	parent.add_child(label)
	return label


func _place(control: Control, anchor: Vector2, at: Vector2, size: Vector2) -> void:
	control.anchor_left = anchor.x
	control.anchor_top = anchor.y
	control.anchor_right = anchor.x
	control.anchor_bottom = anchor.y
	control.offset_left = at.x
	control.offset_top = at.y
	control.offset_right = at.x + size.x
	control.offset_bottom = at.y + size.y


func _style(color: Color, radius: int, border := Color.TRANSPARENT) -> StyleBoxFlat:
	var style := StyleBoxFlat.new()
	style.bg_color = color
	style.set_corner_radius_all(radius)
	style.border_color = border
	if border.a > 0.0:
		style.set_border_width_all(1)
	return style
