extends Node3D

const ART_PIXELS := Vector2(1672.0, 941.0)
const GRID := Vector2i(74, 50)
const TILE := 0.84
const MAP_SIZE := Vector2(GRID) * TILE
const ORIGIN := -MAP_SIZE * 0.5
const START := Vector2(809, 602)
const CAMP := Vector2(918, 556)
const ALTAR := Vector2(1413, 160)
const BOSS := Vector2(1482, 130)
const SPAWNS := [Vector2(139, 877), Vector2(458, 758), Vector2(607, 708), Vector2(1403, 527), Vector2(1580, 508), Vector2(1553, 149)]
const DEPOSITS := [Vector2(100, 882), Vector2(264, 847), Vector2(474, 732), Vector2(661, 641), Vector2(956, 569), Vector2(1256, 521), Vector2(1470, 511), Vector2(1621, 525), Vector2(763, 292), Vector2(1320, 208)]
const ART = preload("res://assets/tidal-ruins.png")
const SHADE = preload("res://materials/ruins.gdshader")

# These footprints follow the inner edges of the stonework in the reference image.
const LOWER_BRIDGE := [
	Vector2(0, 879), Vector2(124, 824), Vector2(302, 754), Vector2(493, 681),
	Vector2(648, 610), Vector2(802, 562), Vector2(1005, 501), Vector2(1101, 476),
	Vector2(1222, 507), Vector2(1320, 498), Vector2(1413, 473), Vector2(1511, 480),
	Vector2(1627, 477), Vector2(1672, 503), Vector2(1672, 555), Vector2(1576, 552),
	Vector2(1514, 530), Vector2(1398, 550), Vector2(1360, 565), Vector2(1245, 602),
	Vector2(1146, 599), Vector2(1070, 603), Vector2(991, 635), Vector2(876, 666),
	Vector2(762, 711), Vector2(675, 761), Vector2(570, 781), Vector2(425, 816),
	Vector2(302, 857), Vector2(209, 907), Vector2(149, 941), Vector2(0, 941),
]
const STAIRS := [
	Vector2(1034, 525), Vector2(1088, 440), Vector2(1111, 395), Vector2(1155, 335),
	Vector2(1206, 248), Vector2(1340, 281), Vector2(1288, 375), Vector2(1257, 456),
	Vector2(1214, 538),
]
const UPPER_TERRACE := [
	Vector2(1173, 246), Vector2(1200, 195), Vector2(1263, 166), Vector2(1303, 130),
	Vector2(1411, 108), Vector2(1513, 74), Vector2(1570, 46), Vector2(1672, 45),
	Vector2(1672, 145), Vector2(1532, 188), Vector2(1453, 233), Vector2(1383, 252),
	Vector2(1330, 304), Vector2(1210, 273),
]
const SLUICE_WALK := [
	Vector2(654, 258), Vector2(741, 271), Vector2(866, 294), Vector2(984, 327),
	Vector2(1040, 346), Vector2(1148, 376), Vector2(1121, 425), Vector2(1033, 400),
	Vector2(965, 376), Vector2(857, 348), Vector2(744, 316), Vector2(657, 295),
]

enum Ground { WATER, BRIDGE, STAIR, TERRACE, SLUICE }

var deposits: Array[Node3D] = []
var tiles := PackedInt32Array()
var navigation := AStarGrid2D.new()
var map_image: ImageTexture
var terrain_material: ShaderMaterial
var camp_light: MeshInstance3D
var altar_ring: MeshInstance3D


func _ready() -> void:
	_create_layout()
	_bake_navigation()
	_build_terrain()
	_build_landmarks()
	_build_deposits()
	set_light(0.0)


func map_point(pixels: Vector2) -> Vector2:
	return ORIGIN + pixels / ART_PIXELS * MAP_SIZE


func _art_point(at: Vector2) -> Vector2:
	return (at - ORIGIN) / MAP_SIZE * ART_PIXELS


func _create_layout() -> void:
	tiles.resize(GRID.x * GRID.y)
	var lower := PackedVector2Array(LOWER_BRIDGE)
	var stairs := PackedVector2Array(STAIRS)
	var terrace := PackedVector2Array(UPPER_TERRACE)
	var sluice := PackedVector2Array(SLUICE_WALK)
	for z in range(GRID.y):
		for x in range(GRID.x):
			var at := _art_point(center(Vector2i(x, z)))
			var tile := Ground.WATER
			if Geometry2D.is_point_in_polygon(at, lower):
				tile = Ground.BRIDGE
			elif Geometry2D.is_point_in_polygon(at, stairs):
				tile = Ground.STAIR
			elif Geometry2D.is_point_in_polygon(at, terrace):
				tile = Ground.TERRACE
			elif Geometry2D.is_point_in_polygon(at, sluice):
				tile = Ground.SLUICE
			tiles[z * GRID.x + x] = tile


func tile_at(cell: Vector2i) -> int:
	if not Rect2i(Vector2i.ZERO, GRID).has_point(cell):
		return Ground.WATER
	return tiles[cell.y * GRID.x + cell.x]


func center(cell: Vector2i) -> Vector2:
	return ORIGIN + (Vector2(cell) + Vector2(0.5, 0.5)) * TILE


func cell_for(at: Vector2) -> Vector2i:
	return Vector2i(((at - ORIGIN) / TILE).floor())


func position_on_land(at: Vector2) -> Vector3:
	return Vector3(at.x, 0.0, at.y)


func slide_on_land(at: Vector2, movement: Vector2, radius: float) -> Vector2:
	if movement == Vector2.ZERO:
		return at
	var steps := maxi(1, ceili(movement.length() / (TILE * 0.42)))
	var step := movement / steps
	for _i in steps:
		var horizontal := at + Vector2(step.x, 0.0)
		if _walkable_circle(horizontal, radius):
			at = horizontal
		var vertical := at + Vector2(0.0, step.y)
		if _walkable_circle(vertical, radius):
			at = vertical
	return at


func trace_on_land(at: Vector2, movement: Vector2, radius: float) -> Vector2:
	var steps := maxi(1, ceili(movement.length() / (TILE * 0.29)))
	var reached := at
	for i in range(1, steps + 1):
		var next := at + movement * (float(i) / steps)
		if not _walkable_circle(next, radius):
			break
		reached = next
	return reached


func _walkable_circle(at: Vector2, radius: float) -> bool:
	for direction in [Vector2.LEFT, Vector2.RIGHT, Vector2.UP, Vector2.DOWN]:
		if tile_at(cell_for(at + direction * radius)) == Ground.WATER:
			return false
	return true


func route(from: Vector2, to: Vector2) -> PackedVector2Array:
	var cells := navigation.get_id_path(cell_for(from), cell_for(to))
	var result := PackedVector2Array()
	for i in range(1, cells.size()):
		result.push_back(center(cells[i]))
	return result


func _bake_navigation() -> void:
	navigation.region = Rect2i(Vector2i.ZERO, GRID)
	navigation.diagonal_mode = AStarGrid2D.DIAGONAL_MODE_ONLY_IF_NO_OBSTACLES
	navigation.update()
	var image := Image.create(GRID.x, GRID.y, false, Image.FORMAT_RGBA8)
	var tones := [Color("21585c"), Color("c6ae89"), Color("e1c397"), Color("bcac84"), Color("acb09b")]
	for z in range(GRID.y):
		for x in range(GRID.x):
			var cell := Vector2i(x, z)
			var tile := tile_at(cell)
			if tile == Ground.WATER:
				navigation.set_point_solid(cell)
			image.set_pixel(x, z, tones[tile])
	map_image = ImageTexture.create_from_image(image)


func _build_terrain() -> void:
	terrain_material = ShaderMaterial.new()
	terrain_material.shader = SHADE
	terrain_material.set_shader_parameter("terrain", ART)
	terrain_material.set_shader_parameter("camp_uv", CAMP / ART_PIXELS)
	var ground := PlaneMesh.new()
	ground.size = MAP_SIZE
	var plane := MeshInstance3D.new()
	plane.mesh = ground
	plane.material_override = terrain_material
	plane.position.y = -0.034
	plane.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	add_child(plane)

	var scene_light := WorldEnvironment.new()
	var environment := Environment.new()
	environment.background_mode = Environment.BG_COLOR
	environment.background_color = Color("174a4e")
	environment.ambient_light_source = Environment.AMBIENT_SOURCE_COLOR
	environment.ambient_light_color = Color("eadbc3")
	environment.ambient_light_energy = 0.82
	scene_light.environment = environment
	add_child(scene_light)


func _build_landmarks() -> void:
	var at := position_on_land(map_point(CAMP))
	_column(self, at + Vector3.UP * 0.09, 0.44, 0.18, _mat(Color("a0997f")), 8)
	_column(self, at + Vector3.UP * 0.27, 0.18, 0.34, _mat(Color("5d4839")), 7)
	camp_light = _column(self, at + Vector3.UP * 0.53, 0.19, 0.17, _mat(Color("ffbe65"), 1.4), 7)
	_column(self, at + Vector3.UP * 0.63, 0.22, 0.09, _mat(Color("715441")), 7, 0.12)

	var ring := TorusMesh.new()
	ring.inner_radius = 1.19
	ring.outer_radius = 1.25
	ring.rings = 32
	ring.ring_segments = 5
	altar_ring = MeshInstance3D.new()
	altar_ring.mesh = ring
	altar_ring.material_override = _mat(Color("b8e4a8"), 0.85)
	altar_ring.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	altar_ring.position = position_on_land(map_point(ALTAR)) + Vector3.UP * 0.065
	add_child(altar_ring)
	altar_ring.hide()


func _build_deposits() -> void:
	var stone := _mat(Color("706b52"))
	var jade := _mat(Color("5eaa9d"), 0.18)
	var gold := _mat(Color("d6a765"), 0.16)
	for i in DEPOSITS.size():
		var deposit := Node3D.new()
		deposit.position = position_on_land(map_point(DEPOSITS[i]))
		add_child(deposit)
		deposits.append(deposit)
		_column(deposit, Vector3(0.0, 0.07, 0.0), 0.37, 0.14, stone, 7)
		for shard in 3:
			var offset := Vector3(-0.21 + shard * 0.19, 0.21 + (shard % 2) * 0.09, 0.016 * shard)
			var crystal := _column(deposit, offset, 0.100 + (shard % 2) * 0.04, 0.34 + (shard % 2) * 0.22, jade if i % 3 else gold, 5, 0.018)
			crystal.rotation.z = (shard - 1) * 0.26


func reset_deposits() -> void:
	for deposit in deposits:
		deposit.show()


func set_altar_ready(active: bool) -> void:
	altar_ring.visible = active


func set_light(night: float) -> void:
	terrain_material.set_shader_parameter("night", night)
	var material := camp_light.material_override as StandardMaterial3D
	material.emission_energy_multiplier = lerpf(0.55, 1.75, night)


func _mat(color: Color, emission := 0.0) -> StandardMaterial3D:
	var mat := StandardMaterial3D.new()
	mat.albedo_color = color
	mat.roughness = 0.88
	if emission > 0.0:
		mat.emission_enabled = true
		mat.emission = color
		mat.emission_energy_multiplier = emission
	return mat


func _column(parent: Node3D, at: Vector3, radius: float, height: float, material: Material, sides := 8, top := -1.0) -> MeshInstance3D:
	var mesh := CylinderMesh.new()
	mesh.top_radius = radius if top < 0.0 else top
	mesh.bottom_radius = radius
	mesh.height = height
	mesh.radial_segments = sides
	mesh.rings = 1
	var instance := MeshInstance3D.new()
	instance.mesh = mesh
	instance.material_override = material
	instance.position = at
	parent.add_child(instance)
	return instance
