extends Control

const Clips = preload("res://animation/combat_clips.gd")
const Stage = preload("res://animation/combat_stage.gd")
const INK := Color("def1f9")
const DIM := Color("a3b9cd")
const CYAN := Color("83ebeb")
const EDGE := Color("294357")

var _stage := Stage.new()
var _categories := Control.new()
var _variants := Control.new()
var _slider := HSlider.new()
var _phase: Label
var _clock: Label
var _note: Label
var _play_button: Button
var _clip: Dictionary
var _playing := true
var _dragging := false
var _seconds := 0.0
var _shown_frame := -1


func _ready() -> void:
	var skin := Theme.new()
	skin.default_font = preload("res://assets/fonts/NotoSansCJKsc-Regular.otf")
	skin.default_font_size = 15
	theme = skin
	_panel(Rect2(0, 0, 960, 540), Color("0a1421"), Color.TRANSPARENT)
	_label("战斗动作与特效", Rect2(25, 14, 370, 34), 24, INK)
	_button(self, "登离机演练", Rect2(550, 15, 134, 29)).pressed.connect(
		func() -> void: get_tree().change_scene_to_file("res://animation/crew_drill.tscn")
	)
	var fx := _button(self, "显示特效", Rect2(694, 15, 109, 29))
	fx.toggle_mode = true
	fx.set_pressed_no_signal(true)
	fx.toggled.connect(_stage.show_effects)
	_button(self, "资产图鉴", Rect2(813, 15, 123, 29)).pressed.connect(
		func() -> void: get_tree().change_scene_to_file("res://animation/motion_gallery.tscn")
	)
	for layer in [_categories, _variants]:
		layer.mouse_filter = Control.MOUSE_FILTER_IGNORE
		add_child(layer)
	var viewport := Control.new()
	viewport.position = Vector2(24, 130)
	viewport.size = Stage.SIZE
	viewport.clip_contents = true
	viewport.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(viewport)
	viewport.add_child(_stage)
	_phase = _label("", Rect2(24, 450, 159, 25), 15, CYAN)
	_clock = _label("", Rect2(794, 450, 142, 25), 14, DIM)
	_clock.horizontal_alignment = HORIZONTAL_ALIGNMENT_RIGHT
	_slider.position = Vector2(194, 449)
	_slider.size = Vector2(589, 29)
	_slider.step = 0.005
	_slider.drag_started.connect(func() -> void: _dragging = true)
	_slider.drag_ended.connect(func(_changed: bool) -> void: _dragging = false)
	_slider.value_changed.connect(seek)
	add_child(_slider)
	_note = _label("", Rect2(24, 484, 675, 33), 14, DIM)
	_button(self, "从头播放", Rect2(716, 485, 101, 31)).pressed.connect(_restart)
	_play_button = _button(self, "暂停", Rect2(827, 485, 109, 31), true)
	_play_button.pressed.connect(_toggle_playing)
	select_animation("frost")


func select_animation(id: String) -> void:
	if not Clips.CLIPS.has(id):
		return
	_clip = Clips.CLIPS[id]
	_stage.select_clip(id)
	_note.text = _clip.note
	_slider.max_value = _clip.duration
	_show_choices(id)
	_restart()


func _show_choices(id: String) -> void:
	for layer in [_categories, _variants]:
		for child in layer.get_children():
			layer.remove_child(child)
			child.queue_free()
	var slot := 0
	for label: String in Clips.GROUPS:
		var ids: Array = Clips.GROUPS[label]
		var active := id in ids
		var tab := _button(_categories, label, Rect2(24 + slot * 112, 55, 102, 28), active)
		tab.pressed.connect(select_animation.bind(ids[0]))
		slot += 1
		if not active:
			continue
		for index in ids.size():
			var clip_id: String = ids[index]
			var option := _button(_variants, Clips.CLIPS[clip_id].title, Rect2(24 + index * 306, 93, 300, 28), clip_id == id)
			option.pressed.connect(select_animation.bind(clip_id))


func _process(delta: float) -> void:
	if _playing and not _dragging and not _clip.is_empty():
		seek(fposmod(_seconds + delta, _clip.duration))


func seek(seconds: float) -> void:
	if _clip.is_empty():
		return
	_seconds = clampf(seconds, 0.0, _clip.duration)
	_slider.set_value_no_signal(_seconds)
	_clock.text = "%.2f / %.2f 秒" % [_seconds, _clip.duration]
	_phase.text = _clip.phases[0][1]
	for step: Array in _clip.phases:
		if _seconds < float(step[0]):
			break
		_phase.text = step[1]
	var frame := floori(_seconds * 24.0)
	if frame != _shown_frame:
		_shown_frame = frame
		_stage.seek(float(frame) / 24.0)


func _restart() -> void:
	_shown_frame = -1
	seek(0.0)
	set_playing(true)


func _toggle_playing() -> void:
	set_playing(not _playing)


func set_playing(play: bool) -> void:
	_playing = play
	_play_button.text = "暂停" if play else "播放"


func _label(caption: String, box: Rect2, font_size: int, color: Color) -> Label:
	var label := Label.new()
	label.text = caption
	label.position = box.position
	label.size = box.size
	label.vertical_alignment = VERTICAL_ALIGNMENT_CENTER
	label.add_theme_font_size_override("font_size", font_size)
	label.add_theme_color_override("font_color", color)
	label.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(label)
	return label


func _button(parent: Control, caption: String, box: Rect2, active: bool = false) -> Button:
	var button := Button.new()
	button.text = caption
	button.position = box.position
	button.size = box.size
	button.mouse_default_cursor_shape = Control.CURSOR_POINTING_HAND
	var normal := Color("193446") if active else Color("142334")
	var rim := Color("5bc4c8") if active else EDGE
	button.add_theme_color_override("font_color", CYAN if active else INK)
	button.add_theme_color_override("font_pressed_color", CYAN)
	button.add_theme_stylebox_override("normal", _style(normal, rim))
	button.add_theme_stylebox_override("hover", _style(normal.lightened(0.13), CYAN))
	button.add_theme_stylebox_override("pressed", _style(Color("234954"), CYAN))
	button.add_theme_stylebox_override("focus", _style(Color.TRANSPARENT, CYAN))
	parent.add_child(button)
	return button


func _panel(box: Rect2, fill: Color, rim: Color) -> void:
	var panel := Panel.new()
	panel.position = box.position
	panel.size = box.size
	panel.mouse_filter = Control.MOUSE_FILTER_IGNORE
	panel.add_theme_stylebox_override("panel", _style(fill, rim))
	add_child(panel)


func _style(fill: Color, rim: Color) -> StyleBoxFlat:
	var box := StyleBoxFlat.new()
	box.bg_color = fill
	box.border_color = rim
	box.set_border_width_all(1)
	box.set_corner_radius_all(3)
	box.content_margin_left = 6.0
	box.content_margin_right = 6.0
	return box
