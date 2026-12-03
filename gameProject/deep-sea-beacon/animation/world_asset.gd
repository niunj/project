extends Node2D
## An individually playable region of a concept atlas. The base art is shared between instances.

const Catalog = preload("res://animation/world_asset_catalog.gd")
const Surface = preload("res://animation/world_asset_surface.gdshader")
const Motion = Catalog.Motion
const ACTION_SECONDS := 1.15
const FRAMES_PER_SECOND := 16.0

@export_enum(
	"ore_t1", "ore_t2", "ore_t3", "ore_t4", "ore_studies",
	"protection", "maintenance", "exploration", "survival",
	"planets", "planet_studies", "empires", "broods",
	"mechs", "mech_actions", "mech_v1", "mech_studies",
	"crimson_units", "moss_units", "brood_troops", "brood_materials", "brood_gear",
	"brood_planets", "brood_ships", "brood_buildings", "brood_effects"
) var collection: String = "ore_t1"
@export_range(0, 9) var asset_index: int = 0
@export var bounds := Vector2(160, 150)
@export var phase_offset: float = 0.0
@export var autoplay := true

var _sprite := Sprite2D.new()
var _foreground := Node2D.new()
var _surface := ShaderMaterial.new()
var _profile := Motion.STONE
var _accent := Color.WHITE
var _emitter_uv := Vector2(0.5, 0.5)
var _frame_layout := Vector2i.ONE
var _art_size := Vector2.ONE
var _fit := 1.0
var _unit := 1.0
var _is_brood := false
var _clock := 0.0
var _frame := -1
var _time := 0.0
var _action_time := ACTION_SECONDS
var _action := 1.0
var _power := 0.0


func _ready() -> void:
	texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	_sprite.region_enabled = true
	_sprite.region_filter_clip_enabled = true
	_surface.shader = Surface
	add_child(_sprite)
	add_child(_foreground)
	_foreground.draw.connect(_draw_front)
	var pack: Dictionary = Catalog.COLLECTIONS[collection]
	configure(collection, clampi(asset_index, 0, pack.items.size() - 1))


func configure(new_collection: String, new_index: int) -> void:
	var pack: Dictionary = Catalog.COLLECTIONS.get(new_collection, {})
	if pack.is_empty() or new_index < 0 or new_index >= pack.items.size():
		push_error("Unknown animated world asset %s[%s]" % [new_collection, new_index])
		return
	collection = new_collection
	asset_index = new_index
	if not is_node_ready():
		return
	var item: Array = pack.items[asset_index]
	_profile = item[1]
	_is_brood = Catalog.RACE_BY_FACTION[Catalog.item_faction(collection, asset_index)] == Catalog.Race.INSECT
	_sprite.material = null if _profile == Motion.STILL else _surface
	_accent = item[3]
	_emitter_uv = item[4] if item.size() > 4 and item[4] is Vector2 else Vector2(0.5, 0.5)
	_frame_layout = pack.get("frames", Vector2i.ONE)
	_sprite.texture = load(Catalog.item_source(collection, asset_index))
	_sprite.region_rect = Rect2(item[2])
	var size_in_atlas := _sprite.region_rect.size
	_fit = minf(bounds.x / size_in_atlas.x, bounds.y / size_in_atlas.y)
	_art_size = size_in_atlas * _fit
	_unit = maxf(_art_size.x, _art_size.y) / 100.0
	_surface.set_shader_parameter("artwork_size", size_in_atlas)
	_surface.set_shader_parameter("light_color", _accent)
	_surface.set_shader_parameter("emitter_uv", _emitter_uv)
	_surface.set_shader_parameter("surface_style", _surface_style())
	_clock = 0.0
	_frame = -1
	_action_time = ACTION_SECONDS
	_sample()
	set_playing(autoplay)


func activate() -> void:
	if _profile == Motion.STILL:
		return
	_action_time = 0.0
	_sample()


func set_playing(playing: bool) -> void:
	autoplay = playing
	set_process(playing and _profile != Motion.STILL)


func _process(delta: float) -> void:
	_clock += delta
	_action_time = minf(_action_time + delta, ACTION_SECONDS)
	var frame := floori(_clock * FRAMES_PER_SECOND)
	if frame != _frame:
		_frame = frame
		_sample()


func _sample() -> void:
	_time = floorf((_clock + phase_offset) * FRAMES_PER_SECOND) / FRAMES_PER_SECOND
	_action = _action_time / ACTION_SECONDS
	_power = smoothstep(0.0, 0.13, _action) * (1.0 - smoothstep(0.25, 1.0, _action))
	_sprite.position = Vector2.ZERO
	_sprite.rotation = 0.0
	_sprite.scale = Vector2.ONE * _fit
	match _profile:
		Motion.BREATH:
			var pulse := sin(_time * 3.3) * 0.012 + _power * 0.024
			_sprite.scale = Vector2(1.0 + pulse * 0.5, 1.0 + pulse) * _fit
		Motion.GLIDE:
			var heading := -1.0 if collection == "brood_ships" else 1.0
			_sprite.position = Vector2(heading * 10.0 * _power, sin(_time * 3.0) * 3.0 - 5.0 * _power).round() * _unit
			_sprite.rotation = sin(_time * 2.1) * 0.035 + _power * 0.07
		Motion.MECH_EVOLUTION, Motion.MECH_ACTION:
			_advance_mech_frame()
		Motion.WARP:
			_sprite.position.y = roundf(sin(_time * 2.9) * 5.0 * _unit - _power * 5.0 * _unit)
			_sprite.rotation = sin(_time * 1.9) * 0.035
		Motion.TOOL, Motion.SPRAY, Motion.THRUST:
			_sprite.position = (Vector2(4.0, -1.0) * _unit * _power).round()
		Motion.CORE:
			_sprite.position.y = roundf(-_power * _unit * 5.0)
		Motion.TETHER:
			_sprite.rotation = sin(_action * TAU) * 0.13 * _power
	_surface.set_shader_parameter("clock", _time)
	_surface.set_shader_parameter("power", _power)
	queue_redraw()
	_foreground.queue_redraw()


func _advance_mech_frame() -> void:
	var index: int
	if _profile == Motion.MECH_EVOLUTION:
		index = mini(floori(_action * 3.0), 2) if _action < 1.0 else floori(_time / 2.3) % 3
	elif _action < 1.0:
		index = 4 + mini(floori(_action * 4.0), 3)
	else:
		var cycle := fposmod(_time, 3.6)
		if cycle < 0.9 or cycle > 3.05:
			index = 0
		elif cycle < 2.7:
			index = 1 + floori((cycle - 0.9) * 6.0) % 2
		else:
			index = 3
	var column := index % _frame_layout.x
	var row := floori(float(index) / _frame_layout.x)
	var pitch := _sprite.texture.get_size() / Vector2(_frame_layout)
	_sprite.region_rect.position = (Vector2(column, row) * pitch).floor()


func _surface_style() -> int:
	if _is_brood and _profile != Motion.PLANET:
		return 4
	match _profile:
		Motion.STONE:
			return 0
		Motion.PLANET:
			return 2
		Motion.SCAN, Motion.RADAR:
			return 3
		_:
			return 1


func _draw() -> void:
	match _profile:
		Motion.WARP:
			_orbit(false, false)
		Motion.PLANET:
			_orbit(false, true)
		Motion.PURIFY:
			var base := Vector2(0, _art_size.y * 0.36)
			for wave in 2:
				var p := fposmod(_time * 0.62 + wave * 0.5, 1.0)
				_ellipse(self, base, Vector2(13, 6) * _unit * (1.0 + p * 3.6), _accent, (1.0 - p) * (0.39 + _power * 0.54))
		Motion.THRUST, Motion.TOOL, Motion.SPRAY, Motion.TETHER:
			_draw_discharge()
		Motion.CORE, Motion.SHIELD:
			var p := _action if _action < 1.0 else fposmod(_time * 0.50, 1.0)
			var radius := _unit * (20.0 + p * (48.0 if _action < 1.0 else 26.0))
			_ellipse(self, Vector2.ZERO, Vector2(radius, radius * 0.83), _accent, (1.0 - p) * (0.28 + _power * 0.66), 18 if _is_brood else 6)
		Motion.BEACON:
			var p := fposmod(_time * 0.72, 1.0)
			_ellipse(self, _anchor(), Vector2(16, 13) * _unit * (1.0 + p * 2.6), _accent, (1.0 - p) * (0.52 + _power * 0.42))


func _draw_front() -> void:
	var origin := _anchor()
	match _profile:
		Motion.WARP:
			_orbit(true, false)
		Motion.PLANET:
			_orbit(true, true)
		Motion.SPORES:
			for index in 7:
				var age := fposmod(_time * 0.74 + index * 0.147, 1.0)
				var spread := sin(index * 4.1) * age * (0.24 + _power * 0.28)
				var rise := 0.07 - age * (0.30 + _power * 0.28)
				var point := origin + _art_size * Vector2(spread, rise)
				_dot(_foreground, point, _unit * (2.0 + index % 3 * 0.5), _accent, sin(PI * age) * (0.52 + _power * 0.42))
		Motion.BUBBLES:
			for index in 5:
				var age := fposmod(_time * 0.81 + float(index) / 5.0, 1.0)
				var x := sin(float(index) * 4.0 + age * 5.0) * _art_size.x * 0.15
				var y := (0.12 - age * 0.29) * _art_size.y
				_dot(_foreground, origin + Vector2(x, y), (1.8 + float(index % 2) + _power) * _unit, _accent, sin(PI * age) * (0.57 + _power * 0.38))
		Motion.GAUGE:
			var angle := -1.5 + 0.62 * sin(_time * 3.0) + _power * 1.1
			_foreground.draw_line(origin.round(), (origin + Vector2.from_angle(angle) * _unit * 7.0).round(), Color("ffe8a3"), maxf(1.0, _unit))
		Motion.FAN, Motion.RADAR:
			var radius := _unit * (7.0 if _profile == Motion.FAN else 17.0 + _power * 10.0)
			var angle := _time * (5.4 if _profile == Motion.FAN else 3.0)
			for index in 3:
				var ray := angle - index * (TAU / 3.0 if _profile == Motion.FAN else 0.17)
				var tip := origin + Vector2.from_angle(ray) * Vector2(radius, radius * 0.55)
				_foreground.draw_line(origin.round(), tip.round(), Color(_accent, 0.73 - index * 0.17), maxf(_unit, 1.0))
			if _profile == Motion.RADAR:
				_ellipse(_foreground, origin, Vector2(radius, radius * 0.55), _accent, 0.47)
		Motion.CRYSTAL, Motion.VEIN:
			var period := fposmod(_time * 0.56, 1.0)
			var glow := sin(PI * period) * (0.42 + _power * 0.48)
			var point := origin + _art_size * Vector2(-0.13 + period * 0.27, 0.18 - period * 0.34)
			_cross(point, glow, 4.5 if _profile == Motion.CRYSTAL else 2.5)
		Motion.TOOL:
			_cross(origin, _pulse(3.1) * 0.45 + _power * 0.55, 5.0)
		Motion.STATUS, Motion.BEACON:
			_cross(origin, _pulse(2.6) * 0.59 + _power * 0.41, 5.0)
		Motion.CORE, Motion.SHIELD:
			_cross(origin, 0.27 + _power * 0.73, 7.0)
			_draw_field(origin)


func _draw_field(origin: Vector2) -> void:
	if _action >= 1.0:
		return
	var radius := (15.0 + 47.0 * smoothstep(0.0, 0.78, _action)) * _unit
	if _profile == Motion.SHIELD:
		_ellipse(_foreground, origin, Vector2(radius, radius * 0.58), _accent, _power * 0.88, 18 if _is_brood else 6)
		return
	for index in 6:
		var angle := index * TAU / 6.0 - _time * 3.6
		var point := origin + Vector2.from_angle(angle) * Vector2(radius, radius * 0.69)
		_dot(_foreground, point, _unit * 3.0, _accent, _power * 0.94)


func _draw_discharge() -> void:
	var origin := _anchor()
	if _profile == Motion.TETHER:
		var extent := _unit * (10.0 + sin(_action * PI) * 28.0) if _action < 1.0 else _unit * 7.0
		var end := origin + Vector2(-extent, extent * 0.55)
		draw_line(origin.round(), end.round(), Color(_accent, 0.31 + _power * 0.62), maxf(1.0, _unit * 1.5))
		_dot(self, end, _unit * 2.5, _accent, 0.42 + _power * 0.55)
		return
	var strength := 0.14 + _pulse(2.3) * 0.25 + _power * 0.60
	var travel := 26.0 if _profile == Motion.THRUST else 18.0
	if _profile == Motion.THRUST:
		var flame := Vector2(-1.0, 0.27) * _unit * (12.0 + strength * 25.0)
		draw_colored_polygon(PackedVector2Array([
			origin + Vector2(0, -5) * _unit, origin + flame,
			origin + Vector2(0, 8) * _unit
		]), Color(_accent, strength * 0.81))
	for index in 8:
		var age := fposmod(_time * 2.0 + index * 0.13, 1.0)
		var scatter := sin(index * 2.79) * 0.43
		var direction := Vector2(-1.0, 0.24 + scatter)
		if _profile == Motion.TOOL and _emitter_uv.x > 0.3:
			direction = Vector2(scatter * 1.7, 0.85)
		var point := origin + direction * (travel + _power * 28.0) * _unit * age
		_dot(self, point, _unit * (1.4 + strength * (1.0 - age)), _accent, (1.0 - age) * strength)


func _orbit(front: bool, is_planet: bool) -> void:
	var angle := _time * (1.15 if is_planet else 2.42)
	var radius := Vector2(_art_size.x * 0.68, _art_size.y * (0.33 if is_planet else 0.29))
	var canvas := _foreground if front else self
	var start := 0.0 if front else PI
	var points := PackedVector2Array()
	for step in 19:
		points.append((Vector2.from_angle(start + PI * step / 18.0) * radius).rotated(-0.28).round())
	canvas.draw_polyline(points, Color(_accent, (0.30 if is_planet else 0.47) + _power * 0.40), maxf(_unit, 1.0))
	for index in (3 if is_planet else 5):
		var at := angle + index * (0.14 if is_planet else 0.40)
		if (sin(at) >= 0.0) != front:
			continue
		var point := (Vector2.from_angle(at) * radius).rotated(-0.28).round()
		var size := _unit * (4.0 if index == 0 else 2.0)
		_dot(canvas, point, size, _accent, 0.97 - index * 0.12)
		if is_planet and not _is_brood and index == 0:
			canvas.draw_rect(Rect2(point - Vector2(6, 1) * _unit, Vector2(12, 2) * _unit), Color(_accent, 0.78))


func _ellipse(canvas: Node2D, center: Vector2, radius: Vector2, color: Color, alpha: float, segments: int = 24) -> void:
	var points := PackedVector2Array()
	for index in range(segments + 1):
		points.append((center + Vector2.from_angle(TAU * index / segments) * radius).round())
	canvas.draw_polyline(points, Color(color, alpha), maxf(_unit, 1.0))


func _cross(point: Vector2, alpha: float, radius: float) -> void:
	if _is_brood:
		_dot(_foreground, point, _unit * (2.0 + alpha * 2.0), _accent, alpha)
		return
	var reach := maxf(roundf(radius * _unit * (0.6 + alpha)), 1.0)
	var ink := Color(_accent, alpha)
	point = point.round()
	_foreground.draw_line(point - Vector2(reach, 0), point + Vector2(reach, 0), ink, maxf(1.0, _unit))
	_foreground.draw_line(point - Vector2(0, reach), point + Vector2(0, reach), ink, maxf(1.0, _unit))
	_dot(_foreground, point, _unit * 2.0, Color.WHITE, alpha * 0.78)


func _anchor() -> Vector2:
	return (_emitter_uv - Vector2(0.5, 0.5)) * _art_size + _sprite.position


func _pulse(speed: float) -> float:
	return pow(0.5 + 0.5 * cos(_time * speed * PI), 4.0)


func _dot(canvas: Node2D, point: Vector2, size: float, color: Color, alpha: float) -> void:
	var pixel := maxf(1.0, roundf(size))
	canvas.draw_rect(Rect2((point - Vector2.ONE * pixel * 0.5).round(), Vector2.ONE * pixel), Color(color, alpha))
