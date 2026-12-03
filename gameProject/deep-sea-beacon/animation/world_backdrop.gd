extends Node2D
## Animated overlays registered to the original 16:9 environment plates.

const PLATES := [
	"res://assets/world-concepts/human-orbital-port.png",
	"res://assets/world-concepts/human-mining-zone.png",
	"res://assets/broods/organic/crimson-nest.png",
	"res://assets/broods/organic/moss-valley.png",
]
const SHUTTLE := preload("res://assets/ships/fleets/dawn-fleet/scout.tres")
const CYAN := Color("87f5ff")
const AMBER := Color("ffcf77")

@export_enum("轨道港", "机械矿区", "赤巢巢城", "绿络脉谷") var site := 0
@export var bounds := Vector2(640, 360)
@export var autoplay := true

var _plate: Texture2D
var _clock := 0.0
var _frame := -1
var _trigger := 1.6


func _ready() -> void:
	texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	_plate = load(source_path())
	set_playing(autoplay)


func source_path() -> String:
	return PLATES[site]


func set_playing(playing: bool) -> void:
	autoplay = playing
	set_process(playing)


func activate() -> void:
	_trigger = 0.0
	queue_redraw()


func _process(delta: float) -> void:
	_clock += delta
	_trigger = minf(_trigger + delta, 1.6)
	var frame := floori(_clock * 20.0)
	if frame != _frame:
		_frame = frame
		queue_redraw()


func _draw() -> void:
	if _plate == null:
		return
	draw_texture_rect(_plate, Rect2(Vector2.ZERO, bounds), false)
	var t := _frame / 20.0
	var surge := sin(_trigger / 1.6 * PI)
	match site:
		0:
			_draw_port(t, surge)
		1:
			_draw_mine(t, surge)
		2, 3:
			_draw_brood_spores(t, surge)


func _draw_brood_spores(t: float, surge: float) -> void:
	var color := AMBER if site == 2 else Color("9be8bd")
	var sources := [Vector2(0.13, 0.23), Vector2(0.44, 0.16), Vector2(0.88, 0.31)]
	if site == 3:
		sources = [Vector2(0.12, 0.22), Vector2(0.31, 0.17), Vector2(0.91, 0.21)]
	for index in 10:
		var age := fposmod(t * 0.41 + index * 0.173 + surge * 0.18, 1.0)
		var spread := sin(index * 4.1) * age * (0.023 + surge * 0.046)
		var rise := age * (0.09 + surge * 0.055)
		var point: Vector2 = sources[index % sources.size()] + Vector2(spread, -rise)
		_lamp(point, Vector2(2, 2), color, sin(PI * age) * (0.40 + 0.45 * surge))


func _draw_port(t: float, surge: float) -> void:
	var upper_left := Vector2(0.855, 0.486)
	var lower_left := Vector2(0.855, 0.628)
	var upper_right := Vector2(0.901, 0.552)
	var lower_right := Vector2(0.901, 0.701)
	var position_in_gate := fposmod(t * 0.66, 1.0)
	var beam := 0.047 + surge * 0.065
	var from := upper_left.lerp(lower_left, position_in_gate)
	var to := upper_right.lerp(lower_right, position_in_gate)
	var next_from := upper_left.lerp(lower_left, minf(1.0, position_in_gate + beam * 4.0))
	var next_to := upper_right.lerp(lower_right, minf(1.0, position_in_gate + beam * 4.0))
	_quad(from, to, next_to, next_from, Color(CYAN, 0.23 + surge * 0.21))
	_line(from, to, Color(CYAN, 0.83), 2.0)
	for i in 8:
		var x := 0.855 + i * 0.0065
		var y := 0.507 + i * 0.008 + fposmod(t * 0.31 + i * 0.236, 1.0) * 0.123
		_lamp(Vector2(x, y), Vector2(2.0, 3.0), CYAN, 0.60)
	_running_lights(t, [0.341, 0.445, 0.563, 0.681], 0.292, surge)
	var crossing := fposmod(t * 0.14, 1.0)
	var shuttle := _point(Vector2(lerpf(0.311, 0.760, crossing), 0.146 - sin(crossing * PI) * 0.077))
	var size_px := Vector2(35, 24) * bounds.x / 640.0
	var visibility := smoothstep(0.0, 0.12, crossing) * (1.0 - smoothstep(0.85, 1.0, crossing))
	draw_texture_rect(SHUTTLE, Rect2(shuttle - size_px * 0.5, size_px), false, Color(1, 1, 1, visibility))
	for i in 6:
		var offset := Vector2(0.005 * (i + 1), -0.0013 * i)
		_lamp(shuttle / bounds - offset, Vector2(2, 1), CYAN, visibility * (1.0 - i / 7.0) * 0.79)
	_lamp(Vector2(0.289, 0.033), Vector2(3, 9), AMBER, 0.23 + 0.58 * _blink(t, 1.05))


func _draw_mine(t: float, surge: float) -> void:
	_running_lights(t, [0.311, 0.416, 0.526, 0.639], 0.292, surge)
	# The three projected collars follow the perspective of the existing drill spindle.
	for collar in 3:
		var center := Vector2(0.121 + collar * 0.025, 0.249 + collar * 0.025)
		var radius := Vector2(0.029 - collar * 0.005, 0.064 - collar * 0.009)
		var angle := t * 5.4 - collar * 0.64
		for segment in 6:
			var tip := Vector2.from_angle(angle - segment * 0.16) * radius
			var tail := Vector2.from_angle(angle - (segment + 1) * 0.16) * radius
			_line(center + tail, center + tip, Color(CYAN, (0.82 - segment * 0.12) * (0.67 + surge * 0.33)), 1.0 + surge)
	for i in 13:
		var age := fposmod(t * (0.81 + (i % 3) * 0.17) + i * 0.135, 1.0)
		var direction := Vector2(0.019 + (i % 5) * 0.016, -0.04 + sin(i * 4.8) * 0.068)
		var point := Vector2(0.222, 0.349) + direction * age + Vector2(0, 0.07 * age * age)
		_lamp(point, Vector2(2, 2), AMBER, (1.0 - age) * (0.51 + surge * 0.46))
	# Amber position markers travel with the cargo, along the slope of the conveyor.
	for i in 5:
		var travel := fposmod(t * (0.46 + surge * 0.20) + i * 0.2, 1.0)
		var start := Vector2(0.762, 0.186).lerp(Vector2(0.850, 0.271), travel)
		var strength := sin(travel * PI)
		_line(start, start + Vector2(0.012, 0.014), Color(AMBER, strength * 0.94), 2.0)
	_lamp(Vector2(0.931, 0.070), Vector2(6, 4), AMBER, 0.23 + 0.70 * _blink(t, 1.6))


func _running_lights(t: float, positions: Array, y: float, surge: float) -> void:
	for i in positions.size():
		var flash := _blink(t - i * 0.22, 0.72)
		_lamp(Vector2(positions[i], y), Vector2(20, 4), CYAN, 0.12 + flash * (0.63 + surge * 0.25))


func _blink(t: float, rate: float) -> float:
	return pow(0.5 + 0.5 * sin(t * rate * TAU), 8.0)


func _point(normalized: Vector2) -> Vector2:
	return (normalized * bounds).round()


func _line(from: Vector2, to: Vector2, color: Color, width: float) -> void:
	draw_line(_point(from), _point(to), color, maxf(1.0, width * bounds.x / 640.0))


func _quad(a: Vector2, b: Vector2, c: Vector2, d: Vector2, color: Color) -> void:
	draw_colored_polygon(PackedVector2Array([_point(a), _point(b), _point(c), _point(d)]), color)


func _lamp(at: Vector2, size_px: Vector2, color: Color, strength: float) -> void:
	var scaled := (size_px * bounds.x / 640.0).round().max(Vector2.ONE)
	var center := _point(at)
	draw_rect(Rect2((center - scaled * 0.5).round(), scaled), Color(color, strength))
