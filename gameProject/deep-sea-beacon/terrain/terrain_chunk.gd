extends Node2D
## Renders the ground texture and places features from global coordinates.

const Terrain = preload("res://terrain/terrain_generator.gd")
const Painter = preload("res://terrain/terrain_surface.gd")
const Surface = Terrain.Surface
const SIZE := Terrain.TILE_PIXELS
const WIDTH := Terrain.CHUNK_TILES

var address: Vector2i
var _generator: Terrain
var _station: Texture2D
var _ore: Texture2D
var _scenery: Texture2D
var _stations := PackedVector2Array()
var _deposits := PackedVector2Array()
var _landmarks := PackedVector2Array()
var _grid := false


func build(key: Vector2i, generator: Terrain, surface: Image, ground_material: Material,
	station: Texture2D, ore: Texture2D, scenery: Texture2D) -> void:
	address = key
	_generator = generator
	_station = station
	_ore = ore
	_scenery = scenery
	var ground := Sprite2D.new()
	ground.centered = false
	ground.texture = ImageTexture.create_from_image(surface)
	ground.material = ground_material
	ground.scale = Vector2.ONE * Painter.PIXEL_SIZE
	ground.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	ground.z_index = -1
	add_child(ground)
	var start := key * WIDTH
	for y in WIDTH:
		for x in WIDTH:
			var local := Vector2i(x, y)
			var world := start + local
			var kind := generator.surface_at(world)
			var point := (Vector2(local) + Vector2(0.5, 0.5)) * SIZE
			if kind == Surface.PLATFORM and world == generator.station_tile(world):
				_stations.append(point)
			elif generator.has_ore(world, kind):
				_deposits.append(point)
			elif world == generator.scenery_anchor(world) and generator.has_scenery(world):
				_landmarks.append(point)


func show_grid(enabled: bool) -> void:
	_grid = enabled
	queue_redraw()


func _draw() -> void:
	if _generator == null:
		return
	var accent: Color = _generator.colors[Surface.INLAY]
	for point in _landmarks:
		var tile := address * WIDTH + Terrain.pixel_to_tile(point)
		var variation := _generator.roll(tile, 281)
		var prop_width := float(55 + variation % 30)
		_draw_shadow(point, prop_width * 0.34)
		draw_set_transform(point, 0.0, Vector2(-1 if variation % 2 == 0 else 1, 1))
		_draw_prop(_scenery, Vector2.ZERO, prop_width, Color("c8d5d9"))
		draw_set_transform(Vector2.ZERO)
	for point in _deposits:
		_draw_shadow(point, 9.0)
		draw_arc(point + Vector2(0, 5), 12.0, 0.23, PI - 0.23, 8, Color(accent, 0.72), 1.0)
		_draw_prop(_ore, point + Vector2(0, 3), 26.0)
	for point in _stations:
		_draw_shadow(point + Vector2(0, 8), 33.0)
		_draw_prop(_station, point, 86.0)
		draw_rect(Rect2(point + Vector2(-21, 17), Vector2(4, 4)), accent)
		draw_rect(Rect2(point + Vector2(17, 17), Vector2(4, 4)), accent)
	if _grid:
		var chunk_size := float(Terrain.CHUNK_PIXELS)
		draw_rect(Rect2(0, 0, chunk_size, chunk_size), Color(accent, 0.68), false, 2.0)


func _draw_shadow(point: Vector2, radius: float) -> void:
	draw_set_transform(point + Vector2(3, 5), 0.0, Vector2(1, 0.39))
	draw_circle(Vector2.ZERO, radius, Color(0.02, 0.037, 0.06, 0.30))
	draw_set_transform(Vector2.ZERO)


func _draw_prop(texture: Texture2D, foot: Vector2, width: float, tint: Color = Color.WHITE) -> void:
	var height := width * texture.get_height() / texture.get_width()
	var box := Rect2(foot - Vector2(width * 0.5, height * 0.79), Vector2(width, height))
	draw_texture_rect(texture, box, false, tint)
