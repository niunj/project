extends Node2D
## Independent scene layer for the animation gallery. Sprite poses and effects share a clock.

const Clips = preload("res://animation/combat_clips.gd")
const Art = preload("res://animation/combat_art.gd")
const Vfx = preload("res://animation/combat_vfx.gd")
const DOCK := preload("res://assets/shipyard-combat-background.png")
const ORBIT := preload("res://assets/world-concepts/human-nine-worlds.png")
const SIZE := Vector2(912, 312)
const RECT := Rect2(Vector2.ZERO, SIZE)

var _behind := Vfx.new()
var _actors := Node2D.new()
var _ahead := Vfx.new()
var _textures: Dictionary = {}
var _clip: Dictionary = {}
var _seconds := 0.0


func _ready() -> void:
	texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	_behind.rear = true
	add_child(_behind)
	add_child(_actors)
	_actors.draw.connect(_draw_actors)
	add_child(_ahead)


func select_clip(id: String) -> void:
	_clip = Clips.CLIPS[id]
	for actor: Array in _clip.actors:
		var key: String = actor[0]
		if not _textures.has(key):
			_textures[key] = Art.load_actor(key)
	_behind.events = _clip.effects
	_ahead.events = _clip.effects
	seek(0.0)
	queue_redraw()


func seek(seconds: float) -> void:
	_seconds = clampf(seconds, 0.0, _clip.get("duration", 0.0))
	_behind.seconds = _seconds
	_ahead.seconds = _seconds
	_behind.queue_redraw()
	_actors.queue_redraw()
	_ahead.queue_redraw()


func show_effects(visible_effects: bool) -> void:
	_behind.visible = visible_effects
	_ahead.visible = visible_effects


func _draw() -> void:
	draw_rect(RECT, Color("0b1528"))
	if _clip.get("space", false):
		_draw_orbit()
	else:
		var camera_crop := Rect2(0, 70, DOCK.get_width(), DOCK.get_width() * SIZE.y / SIZE.x)
		draw_texture_rect_region(DOCK, RECT, camera_crop, Color("7d879b"))
		draw_rect(Rect2(0, 212, SIZE.x, 100), Color("060b1548"))
	draw_rect(RECT, Color("94c0d74d"), false, 1.0)


func _draw_orbit() -> void:
	draw_texture_rect_region(ORBIT, Rect2(511, 173, 429, 430), Rect2(847, 448, 356, 349), Color("496c944d"))
	for index in 114:
		var x := float((index * index * 8197 + index * 329) % 912)
		var y := float((index * 1811 + index * index * 729) % 309)
		var size := 2.0 if index % 7 == 0 else 1.0
		var tint := Color(Color("9fb5cc"), 0.14 + float(index % 4) * 0.09)
		draw_rect(Rect2(Vector2(x, y), Vector2.ONE * size), tint)
	var horizon := PackedVector2Array()
	for index in 21:
		var x := index * 46.0
		horizon.append(Vector2(x, 299.0 - x * 0.08 + sin(x / 180.0) * 8.0))
	draw_polyline(horizon, Color("53799650"), 1.0)


func _draw_actors() -> void:
	if _clip.is_empty():
		return
	var is_space: bool = _clip.get("space", false)
	for actor: Array in _clip.actors:
		var tint := Color.WHITE
		if actor.size() > 3:
			if _seconds < actor[4] or _seconds >= actor[5]:
				continue
			tint = actor[3]
			var fade := minf((_seconds - actor[4]) * 8.0, (actor[5] - _seconds) * 7.0)
			tint.a *= clampf(fade, 0.0, 1.0)
		var keys: Array = actor[2]
		var previous: Array = keys[0]
		var next: Array = previous
		for item: Array in keys:
			next = item
			if float(item[0]) > _seconds:
				break
			previous = item
		var foot: Vector2 = previous[1]
		if next[0] > previous[0]:
			var progress := clampf((_seconds - float(previous[0])) / float(next[0] - previous[0]), 0.0, 1.0)
			foot = foot.lerp(next[1], progress)
		var art: Dictionary = _textures[actor[0]]
		Art.draw_pose(_actors, art, previous[2], foot, actor[1], tint, not is_space and tint.a > 0.8)
