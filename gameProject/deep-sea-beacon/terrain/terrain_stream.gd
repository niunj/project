extends Node2D
## Keeps only the viewport and its one-chunk margin resident.

const Terrain = preload("res://terrain/terrain_generator.gd")
const Painter = preload("res://terrain/terrain_surface.gd")
const GroundShader = preload("res://terrain/terrain_surface.gdshader")
const Chunk = preload("res://terrain/terrain_chunk.gd")
const Profiles = Terrain.Profiles
const Catalog = preload("res://animation/world_asset_catalog.gd")
const PREFETCH := Vector2i.ONE

var generator: Terrain
var origin_chunk := Vector2i.ZERO
var show_chunk_grid := false
var _station: Texture2D
var _ore: AtlasTexture
var _scenery: AtlasTexture
var _ground_material := ShaderMaterial.new()
var _chunks: Dictionary[Vector2i, Node2D] = {}
var _pending: Array[Vector2i] = []
var _requested := Rect2i()
var _worker := Thread.new()
var _work_key := Vector2i.ZERO
var _work_revision := -1
var _revision := 0
var _planet := 0


func _ready() -> void:
	texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	_ground_material.shader = GroundShader
	set_process(false)


func reset(planet: int, world_seed: int) -> void:
	_revision += 1
	_planet = planet
	for chunk in _chunks.values():
		remove_child(chunk)
		chunk.queue_free()
	_chunks.clear()
	_pending.clear()
	_requested = Rect2i()
	origin_chunk = Vector2i.ZERO
	_ground_material.set_shader_parameter("absolute_origin", Vector2.ZERO)
	generator = Terrain.new(planet, world_seed)
	_station = load("res://assets/buildings/" + generator.profile.station + ".tres")
	var ore: Array = generator.profile.ore
	_ore = _atlas_region(Catalog.item_source(ore[0], ore[1]), Rect2(Catalog.COLLECTIONS[ore[0]].items[ore[1]][2]))
	_scenery = _atlas_region(Profiles.SCENERY_ATLAS, Profiles.SCENERY_REGIONS[planet])


func _atlas_region(path: String, region: Rect2) -> AtlasTexture:
	var result := AtlasTexture.new()
	result.atlas = load(path)
	result.region = region
	result.filter_clip = true
	return result


func follow(center: Vector2, view_size: Vector2) -> void:
	var low := origin_chunk + Terrain.tile_to_chunk(Terrain.pixel_to_tile(center - view_size / 2.0))
	var high := origin_chunk + Terrain.tile_to_chunk(Terrain.pixel_to_tile(center + view_size / 2.0))
	low -= PREFETCH
	high += PREFETCH
	var window := Rect2i(low, high - low + Vector2i.ONE)
	if _requested == window:
		return
	_requested = window
	for address in _chunks.keys():
		if not window.has_point(address):
			var previous := _chunks[address]
			_chunks.erase(address)
			remove_child(previous)
			previous.queue_free()
	_pending.clear()
	for y in range(window.position.y, window.end.y):
		for x in range(window.position.x, window.end.x):
			var key := Vector2i(x, y)
			var busy := _worker.is_started() and _work_revision == _revision and key == _work_key
			if not _chunks.has(key) and not busy:
				_pending.append(key)
	var middle := center / Terrain.CHUNK_PIXELS
	_pending.sort_custom(func(a: Vector2i, b: Vector2i) -> bool:
		return (Vector2(a - origin_chunk) + Vector2(0.5, 0.5)).distance_squared_to(middle) \
			< (Vector2(b - origin_chunk) + Vector2(0.5, 0.5)).distance_squared_to(middle)
	)
	set_process(_worker.is_started() or not _pending.is_empty())


func _process(_delta: float) -> void:
	if _worker.is_started():
		if _worker.is_alive():
			return
		var image: Image = _worker.wait_to_finish()
		if _work_revision == _revision and _requested.has_point(_work_key):
			_add_chunk(_work_key, image)
	if _pending.is_empty():
		set_process(false)
		return
	_work_key = _pending.pop_front()
	_work_revision = _revision
	# The worker owns its noise resources. All scene-tree changes stay on the main thread.
	var rules := Terrain.new(_planet, generator.seed)
	var result := _worker.start(Painter.build.bind(rules, _work_key))
	if result != OK:
		_add_chunk(_work_key, Painter.build(rules, _work_key))


func _exit_tree() -> void:
	if _worker.is_started():
		_worker.wait_to_finish()


func _add_chunk(key: Vector2i, image: Image) -> void:
	var chunk := Chunk.new()
	chunk.position = Vector2(key - origin_chunk) * Terrain.CHUNK_PIXELS
	chunk.build(key, generator, image, _ground_material, _station, _ore, _scenery)
	chunk.show_grid(show_chunk_grid)
	add_child(chunk)
	_chunks[key] = chunk


func shift_origin(delta_chunks: Vector2i) -> void:
	if delta_chunks == Vector2i.ZERO:
		return
	origin_chunk += delta_chunks
	_ground_material.set_shader_parameter("absolute_origin", Vector2(origin_chunk) * Terrain.CHUNK_PIXELS)
	for key in _chunks:
		_chunks[key].position = Vector2(key - origin_chunk) * Terrain.CHUNK_PIXELS


func local_to_world_tile(local_pixel: Vector2) -> Vector2i:
	return origin_chunk * Terrain.CHUNK_TILES + Terrain.pixel_to_tile(local_pixel)


func set_chunk_grid(enabled: bool) -> void:
	show_chunk_grid = enabled
	for chunk in _chunks.values():
		chunk.show_grid(enabled)


func resident_count() -> int:
	return _chunks.size()
