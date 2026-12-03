extends Control
## Boarding transitions and both combat stances use the same arena and weapon targets.

const Art = preload("res://animation/combat_art.gd")
const Vfx = preload("res://animation/combat_vfx.gd")
const BACKDROP := preload("res://assets/shipyard-combat-background.png")
const AREA := Rect2(0, 0, 912, 352)
const ENTRY_RANGE := 96.0
const TRANSITION := 1.02
const TARGET := Vector2(759, 247)
const INK := Color("e2eff7")
const DIM := Color("aebfce")
const ACCENT := Color("88eff1")

enum Mode { FOOT, BOARDING, MECH, EXITING }
enum Action { IDLE, SHOT, SKILL, DASH, DEFEND }

const TEAMS := [
	["陆衡 · 霜隼", "lu", "frost", "frost_open", Color("85efff"), Vector2(13, -132)],
	["贺砺 · 玄垒", "he", "rampart", "rampart_open", Color("ffd18b"), Vector2(-12, -144)],
	["岑遥 · 弧鲸", "cen", "whale", "whale_open", Color("c4a5ff"), Vector2(8, -105)],
]
const STATE_NAMES := ["人员战斗", "登舱中", "机甲驾驶", "离舱中"]

var _stage := Control.new()
var _deck := Node2D.new()
var _under := Vfx.new()
var _bodies := Node2D.new()
var _above := Vfx.new()
var _roles: Array[Button] = []
var _status: Label
var _context: Label
var _cached: Dictionary = {}
var _events: Array = []
var _team := 0
var _mode := Mode.FOOT
var _action := Action.IDLE
var _clock := 0.0
var _began := 0.0
var _moves_until := 0.0
var _ready_at := 0.0
var _hit_at := -1.0
var _action_at := 0.0
var _path_at := 0.0
var _path_span := 0.0
var _path: PackedVector2Array
var _transfer_from := Vector2.ZERO
var _transfer_to := Vector2.ZERO
var _pilot := Vector2(227, 292)
var _mech := Vector2(389, 270)
var _pilot_left := false
var _mech_left := false


func _ready() -> void:
	var skin := Theme.new()
	skin.default_font = preload("res://assets/fonts/NotoSansCJKsc-Regular.otf")
	skin.default_font_size = 15
	theme = skin
	var background := ColorRect.new()
	background.color = Color("0a1422")
	background.size = Vector2(960, 540)
	background.mouse_filter = Control.MOUSE_FILTER_IGNORE
	add_child(background)
	_label("登离机战斗演练", Rect2(24, 13, 420, 35), 25, INK)
	_button("动作与特效", Rect2(804, 15, 132, 31)).pressed.connect(
		func() -> void: get_tree().change_scene_to_file("res://animation/combat_gallery.tscn")
	)
	for index in TEAMS.size():
		var team: Array = TEAMS[index]
		var button := _button(team[0], Rect2(24 + index * 170, 57, 160, 31))
		button.toggle_mode = true
		button.pressed.connect(select_team.bind(index))
		_roles.append(button)
	_status = _label("", Rect2(734, 59, 202, 30), 18, ACCENT)
	_status.horizontal_alignment = HORIZONTAL_ALIGNMENT_RIGHT
	_stage.position = Vector2(24, 99)
	_stage.size = AREA.size
	_stage.mouse_filter = Control.MOUSE_FILTER_IGNORE
	_stage.clip_contents = true
	_stage.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	add_child(_stage)
	_stage.add_child(_deck)
	_deck.draw.connect(_draw_deck)
	_under.rear = true
	_stage.add_child(_under)
	_stage.add_child(_bodies)
	_bodies.draw.connect(_draw_units)
	_stage.add_child(_above)
	_cached.guard = Art.load_actor("guard")
	_label("WASD 移动   ·   E 登舱 / 离舱   ·   鼠标左键攻击   ·   右键防御   ·   Shift 突进   ·   Q 技能",
		Rect2(24, 467, 912, 27), 15, INK)
	_context = _label("", Rect2(24, 498, 912, 25), 14, DIM)
	select_team(0)


func select_team(index: int) -> void:
	_team = index
	var team: Array = TEAMS[index]
	for key: String in [team[1], team[2], team[3]]:
		if not _cached.has(key):
			_cached[key] = Art.load_actor(key)
	for slot in _roles.size():
		_roles[slot].set_pressed_no_signal(slot == index)
	_mode = Mode.FOOT
	_action = Action.IDLE
	_ready_at = _clock
	_hit_at = -1.0
	_moves_until = 0.0
	_path_span = 0.0
	_pilot = Vector2(227, 292)
	_mech = Vector2(389, 270)
	_pilot_left = false
	_mech_left = false
	_events.clear()
	_update_stage()


func _process(delta: float) -> void:
	_clock += delta
	if _in_transfer():
		if _clock >= _began + TRANSITION:
			_finish_transfer()
	elif _path_span > 0.0:
		_advance_path()
	else:
		var heading := Vector2(
			float(Input.is_physical_key_pressed(KEY_D) or Input.is_physical_key_pressed(KEY_RIGHT)) - float(Input.is_physical_key_pressed(KEY_A) or Input.is_physical_key_pressed(KEY_LEFT)),
			float(Input.is_physical_key_pressed(KEY_S) or Input.is_physical_key_pressed(KEY_DOWN)) - float(Input.is_physical_key_pressed(KEY_W) or Input.is_physical_key_pressed(KEY_UP))
		)
		if heading != Vector2.ZERO:
			move_unit(heading.normalized() * delta * (206.0 if _mode == Mode.MECH else 240.0))
	if _clock > _ready_at and _path_span <= 0.0:
		_action = Action.IDLE
	for index in range(_events.size() - 1, -1, -1):
		var effect: Array = _events[index]
		if _clock >= float(effect[1]) + float(effect[2]):
			_events.remove_at(index)
	_update_stage()


func move_unit(offset: Vector2) -> void:
	if _in_transfer():
		return
	_place_active(_active_foot() + offset)
	_moves_until = _clock + 0.1
	if not is_zero_approx(offset.x):
		_face(offset.x < 0)


func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventKey and event.pressed and not event.is_echo():
		match event.physical_keycode:
			KEY_E:
				toggle_seat()
			KEY_Q:
				use_skill(_aim())
			KEY_SHIFT:
				_dash(_aim())
			_:
				return
		get_viewport().set_input_as_handled()
	if event is InputEventMouseButton and event.pressed and AREA.has_point(_stage.get_local_mouse_position()):
		if event.button_index == MOUSE_BUTTON_LEFT:
			fire(_stage.get_local_mouse_position())
		elif event.button_index == MOUSE_BUTTON_RIGHT:
			_defend(_stage.get_local_mouse_position())


func toggle_seat() -> bool:
	if _in_transfer():
		return false
	if _mode == Mode.FOOT:
		if not _can_board():
			return false
		_transfer_from = _pilot
		_transfer_to = _seat()
		_mode = Mode.BOARDING
	else:
		_transfer_from = _seat()
		var side := 1.0 if _mech.x < 180 else -1.0
		_transfer_to = _clamp_field(_mech + Vector2(side * 113.0, 19))
		_mode = Mode.EXITING
	_began = _clock
	_action = Action.IDLE
	_path_span = 0.0
	_emit("wave", 0.51, _color(), _mech, _mech, 49.0, 0.12)
	return true


func _finish_transfer() -> void:
	if _mode == Mode.BOARDING:
		_mode = Mode.MECH
		_emit("wave", 0.48, _color(), _mech, _mech, 58.0)
	else:
		_mode = Mode.FOOT
		_pilot = _transfer_to
		_pilot_left = false
	_ready_at = _clock


func fire(target: Vector2) -> void:
	if not _start_action(Action.SHOT, 0.43):
		return
	var end := target.clamp(Vector2.ZERO, AREA.size)
	var from := _weapon(end)
	var color := _color()
	var machine := _mode == Mode.MECH
	_emit("bolt", 0.26, color, from, end, 21.0 if machine else 14.0)
	if end.distance_to(_enemy_core()) < 64:
		_mark_hit(0.26, end, color, 53.0 if machine else 37.0)


func use_skill(target: Vector2) -> void:
	if not _start_action(Action.SKILL, 0.9):
		return
	var end := target.clamp(Vector2.ZERO, AREA.size)
	var from := _weapon(end)
	var hue := _color()
	var base := _active_foot()
	var axis := (end - from).normalized()
	var can_hit := true
	match _team:
		0:
			var bend := _clamp_field(base + axis * 67.0 + axis.orthogonal() * 48.0)
			var arrival := _clamp_field(base + axis * (169.0 if _mode == Mode.MECH else 111.0))
			_set_path(PackedVector2Array([base, bend, arrival]), 0.48)
			_emit("trail", 0.34, hue, base - Vector2(0, 15), bend - Vector2(0, 15), 45.0)
			_emit("trail", 0.42, hue, bend - Vector2(0, 18), arrival - Vector2(0, 18), 42.0, 0.22)
			if _mode == Mode.MECH:
				_emit("slash", 0.47, hue, arrival - Vector2(0, 66), arrival + axis * 75.0 - Vector2(0, 66), 98.0, 0.32)
				can_hit = (arrival - Vector2(0, 66)).distance_to(end) < 120.0
			else:
				_emit("bolt", 0.24, hue, arrival - Vector2(0, 58), end, 17.0, 0.44)
		1:
			var reach := 198.0 if _mode == Mode.MECH else 129.0
			_emit("shield", 0.58, hue, from, end, 83.0 if _mode == Mode.MECH else 63.0)
			_emit("fan", 0.56, hue, from, end, reach, 0.34)
			can_hit = from.distance_to(end) <= reach
		2:
			if _mode == Mode.FOOT:
				_emit("drone", 0.98, hue, from, end + Vector2(-24, -24), 28.0)
			else:
				_emit("bolt", 0.28, hue, from, end, 24.0)
			_emit("wave", 0.53, hue, end, end, 74.0, 0.26)
			_emit("wave", 0.66, hue, end, end, 116.0 if _mode == Mode.MECH else 77.0, 0.45)
	if can_hit and end.distance_to(_enemy_core()) < 64:
		_mark_hit(0.59, end, hue, 54.0)


func _defend(target: Vector2) -> void:
	if _team == 0 and _mode == Mode.FOOT:
		_dash(target)
		return
	if not _start_action(Action.DEFEND, 0.56):
		return
	var from := _weapon(target)
	if _team == 0:
		_emit("lock", 0.56, _color(), target, target, 38.0)
		return
	if _team == 2:
		var intercept := from.move_toward(target, 49.0)
		_emit("drone", 0.61, _color(), from, intercept - Vector2(0, 19), 18.0)
	var radius := 91.0 if _mode == Mode.MECH else 57.0
	_emit("shield", 0.56, _color(), from, target, radius)


func _dash(target: Vector2) -> void:
	if not _start_action(Action.DASH, 0.36):
		return
	var start := _active_foot()
	var end := _clamp_field(start + (target - start).normalized() * (110.0 if _mode == Mode.MECH else 74.0))
	_set_path(PackedVector2Array([start, end]), 0.22)
	_emit("trail", 0.40, _color(), start - Vector2(0, 11), end - Vector2(0, 11), 46.0)


func _start_action(action: Action, duration: float) -> bool:
	if _in_transfer() or _clock < _ready_at:
		return false
	_action = action
	_action_at = _clock
	_ready_at = _clock + duration
	return true


func _emit(kind: String, span: float, hue: Color, origin: Vector2, target: Vector2, width: float, delay: float = 0.0) -> void:
	_events.append([kind, _clock + delay, span, hue, origin, target, width])


func _mark_hit(delay: float, hit: Vector2, hue: Color, width: float) -> void:
	_hit_at = _clock + delay
	_emit("impact", 0.49, hue, hit, hit + Vector2(60, -16), width, delay)


func _set_path(points: PackedVector2Array, span: float) -> void:
	_path = points
	_path_at = _clock
	_path_span = span


func _advance_path() -> void:
	var part := clampf((_clock - _path_at) / _path_span, 0, 1) * (_path.size() - 1)
	var key := mini(floori(part), _path.size() - 2)
	_place_active(_path[key].lerp(_path[key + 1], part - key))
	if part >= _path.size() - 1:
		_path_span = 0.0


func _active_foot() -> Vector2:
	return _mech if _mode == Mode.MECH else _pilot


func _place_active(foot: Vector2) -> void:
	if _mode == Mode.MECH:
		_mech = _clamp_field(foot)
	else:
		_pilot = _clamp_field(foot)


func _clamp_field(point: Vector2) -> Vector2:
	var margin := Vector2(153, 216) if _mode == Mode.MECH else Vector2(70, 135)
	return point.clamp(margin, Vector2(AREA.size.x - margin.x, 324))


func _face(left: bool) -> void:
	if _mode == Mode.MECH:
		_mech_left = left
	else:
		_pilot_left = left


func _weapon(target: Vector2) -> Vector2:
	var foot := _active_foot()
	var side := -1.0 if target.x < foot.x else 1.0
	_face(side < 0.0)
	return foot + (Vector2(side * 71, -119) if _mode == Mode.MECH else Vector2(side * 43, -84))


func _seat() -> Vector2:
	var offset: Vector2 = TEAMS[_team][5]
	return _mech + Vector2(offset.x * (-1 if _mech_left else 1), offset.y)


func _aim() -> Vector2:
	var mouse := _stage.get_local_mouse_position()
	return mouse if AREA.has_point(mouse) else _enemy_core()


func _enemy_core() -> Vector2:
	return TARGET - Vector2(10, 81)


func _color() -> Color:
	return TEAMS[_team][4]


func _can_board() -> bool:
	return _pilot.distance_to(_mech) <= ENTRY_RANGE


func _in_transfer() -> bool:
	return _mode == Mode.BOARDING or _mode == Mode.EXITING


func _transfer() -> float:
	return clampf((_clock - _began) / TRANSITION, 0.0, 1.0)


func _update_stage() -> void:
	_status.text = STATE_NAMES[_mode]
	_status.add_theme_color_override("font_color", _color())
	match _mode:
		Mode.FOOT:
			_context.text = "E 进入驾驶舱" if _can_board() else "靠近机甲进入登舱范围"
		Mode.MECH:
			_context.text = "驾驶员已就位 · E 离舱后机甲留在原处"
		Mode.BOARDING:
			_context.text = "舱门打开 · 驾驶员进入"
		Mode.EXITING:
			_context.text = "舱门打开 · 驾驶员着地"
	_under.events = _events
	_above.events = _events
	_under.seconds = _clock
	_above.seconds = _clock
	_under.queue_redraw()
	_above.queue_redraw()
	_bodies.queue_redraw()


func _draw_deck() -> void:
	var crop := Rect2(0, 106, BACKDROP.get_width(), BACKDROP.get_width() * AREA.size.y / AREA.size.x)
	_deck.draw_texture_rect_region(BACKDROP, AREA, crop, Color("8894a8"))
	_deck.draw_rect(AREA, Color("a1cad74d"), false, 1.0)


func _draw_units() -> void:
	var team: Array = TEAMS[_team]
	var hit := _clock - _hit_at
	var reaction := 0.0 if hit < 0.0 or hit > 0.30 else (1.0 - hit / 0.30)
	Art.draw_pose(_bodies, _cached.guard, 0, TARGET + Vector2(15, 0) * reaction, 155.0, Color.WHITE.lightened(reaction * 0.48), true)
	var phase := _transfer()
	var open := _in_transfer() and phase > 0.15 and phase < 0.90
	var machine_art: Dictionary = _cached[team[3] if open else team[2]]
	var machine_pose := _mech_pose() if _mode == Mode.MECH else 0
	var machine_tint := Color.WHITE if _mode == Mode.MECH or open else Color("bcc7d6")
	Art.draw_pose(_bodies, machine_art, machine_pose, _mech, 216.0, machine_tint, true, _mech_left)
	if open:
		var hatch := _seat()
		_bodies.draw_arc(hatch, 17, 0, TAU, 8, Color(_color(), 0.48), 2.0)
	if _mode == Mode.MECH:
		return
	if _in_transfer():
		var progress := smoothstep(0.17, 0.88, phase)
		var at := _transfer_from.lerp(_transfer_to, progress)
		var closing := progress if _mode == Mode.BOARDING else 1.0 - progress
		var height := lerpf(136.0, 77.0, closing)
		var opacity := 1.0 - smoothstep(0.76, 1.0, closing)
		Art.draw_pose(_bodies, _cached[team[1]], 2 if _team != 1 else 1, at, height, Color(Color.WHITE, opacity))
	else:
		var step := -absf(sin(_clock * 14.0)) * 2.5 if _clock < _moves_until else 0.0
		Art.draw_pose(_bodies, _cached[team[1]], _pilot_pose(), _pilot + Vector2(0, step), 136.0, Color.WHITE, true, _pilot_left)
		if _can_board():
			_bodies.draw_arc(_mech, 39, 0, PI, 12, Color(_color(), 0.68), 2.0)


func _mech_pose() -> int:
	match _action:
		Action.SHOT:
			return 3
		Action.SKILL:
			return 4 + mini(floori((_clock - _action_at) * 4.3), 3)
		Action.DEFEND:
			return 5 if _team == 1 else 0
		Action.DASH:
			return 1
	return 1 + floori(_clock * 8.0) % 2 if _clock < _moves_until else 0


func _pilot_pose() -> int:
	match _action:
		Action.SHOT, Action.DEFEND:
			return 1
		Action.SKILL, Action.DASH:
			return 2
	return 0


func _label(caption: String, box: Rect2, font_size: int, color: Color) -> Label:
	var label := Label.new()
	label.position = box.position
	label.size = box.size
	label.text = caption
	label.vertical_alignment = VERTICAL_ALIGNMENT_CENTER
	label.mouse_filter = Control.MOUSE_FILTER_IGNORE
	label.add_theme_color_override("font_color", color)
	label.add_theme_font_size_override("font_size", font_size)
	add_child(label)
	return label


func _button(caption: String, box: Rect2) -> Button:
	var button := Button.new()
	button.position = box.position
	button.size = box.size
	button.text = caption
	button.mouse_default_cursor_shape = Control.CURSOR_POINTING_HAND
	for slot: String in ["normal", "pressed", "hover"]:
		var style := StyleBoxFlat.new()
		style.bg_color = Color("14263a") if slot == "normal" else Color("214655")
		style.border_color = Color("42617a") if slot == "normal" else ACCENT
		style.set_border_width_all(1)
		style.set_corner_radius_all(3)
		button.add_theme_stylebox_override(slot, style)
	add_child(button)
	return button
