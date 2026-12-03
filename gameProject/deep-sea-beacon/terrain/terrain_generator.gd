extends RefCounted
## Coordinates here are global tile coordinates. Chunk boundaries never enter the terrain rules.

const Profiles = preload("res://terrain/planet_profiles.gd")
const Biome = Profiles.Biome
const TILE_PIXELS := 24
const CHUNK_TILES := 32
const CHUNK_PIXELS := TILE_PIXELS * CHUNK_TILES
const SCENERY_SPACING := 5

enum Surface { ABYSS, GROUND, RIM, HAZARD, RIDGE, PLATFORM, INLAY }

var profile: Dictionary
var seed: int
var biome: int
var sector_size: Vector2i
var colors: Array[Color] = []

var _height: FastNoiseLite
var _detail: FastNoiseLite
var _channel: FastNoiseLite


func _init(world_index: int, world_seed: int) -> void:
	profile = Profiles.WORLDS[world_index]
	seed = world_seed
	biome = profile.biome
	sector_size = profile.sector
	for hex: String in profile.palette:
		colors.append(Color(hex))
	_height = _noise(seed, 0.036, 3)
	_detail = _noise(seed + 797, 0.119, 2)
	_channel = _noise(seed + 1859, 0.051, 2)


static func _noise(noise_seed: int, frequency: float, octaves: int) -> FastNoiseLite:
	var result := FastNoiseLite.new()
	result.seed = noise_seed
	result.noise_type = FastNoiseLite.TYPE_SIMPLEX_SMOOTH
	result.frequency = frequency
	result.fractal_type = FastNoiseLite.FRACTAL_FBM
	result.fractal_octaves = octaves
	return result


static func pixel_to_tile(pixel: Vector2) -> Vector2i:
	return Vector2i((pixel / TILE_PIXELS).floor())


static func tile_to_chunk(tile: Vector2i) -> Vector2i:
	return Vector2i(floori(float(tile.x) / CHUNK_TILES), floori(float(tile.y) / CHUNK_TILES))


func roll(at: Vector2i, salt: int = 0) -> int:
	# Mask before the final mix to stay within signed 64-bit integer range.
	var value := (int(at.x) * 73856093 ^ int(at.y) * 19349663 ^ seed * 83492791 ^ salt * 2654435761) & 0x7fffffff
	value = ((value ^ (value >> 16)) * 0x45d9f3b) & 0x7fffffff
	return value ^ (value >> 16)


func sector_local(tile: Vector2i) -> Vector2i:
	return Vector2i(posmod(tile.x, sector_size.x), posmod(tile.y, sector_size.y))


func station_tile(tile: Vector2i) -> Vector2i:
	var origin := tile - sector_local(tile)
	return origin + Vector2i(8 + roll(origin, 13) % 5, 6)


func is_built() -> bool:
	return biome == Biome.DOCK or biome == Biome.INDUSTRY


func surface_at(tile: Vector2i) -> int:
	return sample(Vector2(tile) + Vector2(0.5, 0.5))


func sample(at: Vector2) -> int:
	var loc := Vector2(fposmod(at.x, sector_size.x), fposmod(at.y, sector_size.y))
	var built := is_built()
	if loc.x >= 4.0 and loc.x <= 17.0 and loc.y >= 3.0 and loc.y <= 11.0:
		var y := loc.y
		var origin := Vector2i((at - loc).round())
		var from_station := loc.x - (float(8 + roll(origin, 13) % 5) + 0.5)
		if built and y >= 4.0 and y <= 10.7 and absf(from_station) < 3.5:
			return Surface.INLAY if y >= 10.1 or absf(from_station) > 3.15 else Surface.PLATFORM
		var oval := Vector2(from_station / 3.62, (y - 6.5) / 3.04).length_squared()
		if not built and oval <= 1.0:
			return Surface.INLAY if oval > 0.83 else Surface.PLATFORM

	var h := _height.get_noise_2d(at.x, at.y)
	var d := _detail.get_noise_2d(at.x + 37, at.y - 19)
	var c := _channel.get_noise_2d(at.x - 91, at.y + 52)
	match biome:
		Biome.OCEAN:
			var waterline := h + 0.17 * d - 0.03
			if waterline < -0.18:
				return Surface.ABYSS
			if waterline < -0.065:
				return Surface.HAZARD
			if waterline < 0.035:
				return Surface.RIM
			return Surface.RIDGE if waterline > 0.30 else Surface.GROUND
		Biome.ICE:
			var ice_crack := absf(c + h * 0.24)
			if ice_crack < 0.056:
				return Surface.HAZARD
			if ice_crack < 0.115:
				return Surface.RIM
			return Surface.RIDGE if h > 0.16 else Surface.GROUND
		Biome.DOCK:
			var platform_extent := Vector2(sector_size) - Vector2(6 + roundi(h * 5.0), 5 + roundi(d * 3.0))
			if loc.x >= platform_extent.x or loc.y >= platform_extent.y:
				return Surface.ABYSS
			if loc.x <= 3 or loc.y <= 3 or loc.y == platform_extent.y - 1 or loc.x == platform_extent.x - 1:
				return Surface.RIM
			return Surface.RIDGE if fposmod(loc.y + 2, 8) < 1.8 else Surface.GROUND
		Biome.INDUSTRY:
			var bay := loc - Vector2(4.0, 3.0)
			if bay.x < 0.0 or bay.y < 0.0 or bay.x >= sector_size.x - 7 or bay.y >= sector_size.y - 7:
				return Surface.HAZARD
			var yard := Vector2(fposmod(bay.x + 1.0, 13.0), fposmod(bay.y + 2.0, 12.0))
			if yard.x > 2.0 and yard.x < 10.0 and yard.y > 2.0 and yard.y < 8.5:
				return Surface.RIDGE
			if bay.x < 0.68 or bay.y < 0.68:
				return Surface.RIM
			return Surface.GROUND
		Biome.QUARRY:
			var bench := h * 0.85 + d * 0.14 + 0.12 * sin(at.x * 0.16 + at.y * 0.07)
			if bench < -0.23:
				return Surface.HAZARD
			if bench < -0.065:
				return Surface.GROUND
			if bench < 0.16:
				return Surface.RIM
			return Surface.RIDGE
		Biome.LAVA:
			var lava := absf(c - h * 0.35 + 0.035)
			if lava < 0.104:
				return Surface.HAZARD
			if lava < 0.171:
				return Surface.RIM
			return Surface.RIDGE if h > 0.15 else Surface.GROUND
		Biome.DUNES:
			var dune := sin(at.x * 0.21 + at.y * 0.27 + h * 4.1) + d * 0.48
			if dune > 0.71:
				return Surface.RIDGE
			if dune < -0.66:
				return Surface.RIM
			return Surface.GROUND
		Biome.TWILIGHT:
			var terminator := sin(at.x * 0.096 - at.y * 0.026 + c * 2.0) + h * 0.47
			if terminator < -0.33:
				return Surface.HAZARD if h < -0.23 else Surface.ABYSS
			if absf(terminator) < 0.23:
				return Surface.RIM
			return Surface.RIDGE if h > 0.12 else Surface.GROUND
		Biome.CRATERS:
			var crater := loc - Vector2(sector_size) * Vector2(0.57, 0.25)
			var ring := crater.length() + c * 4.0
			if ring < 4.4:
				return Surface.HAZARD
			if ring < 6.9:
				return Surface.RIM
			return Surface.RIDGE if h + d * 0.22 > 0.15 else Surface.GROUND
	return Surface.GROUND


func scenery_anchor(tile: Vector2i) -> Vector2i:
	var block := tile - Vector2i(posmod(tile.x, SCENERY_SPACING), posmod(tile.y, SCENERY_SPACING))
	var placement := roll(block, 54)
	return block + Vector2i(1 + placement % 3, 1 + (placement >> 7) % 3)


func has_scenery(tile: Vector2i) -> bool:
	var band := _channel.get_noise_2d(tile.x + 127, tile.y - 244)
	var chance := 52 if band > -0.04 else 19
	if roll(tile, 63) % 100 >= chance:
		return false
	var kind := surface_at(tile)
	if kind != Surface.GROUND and kind != Surface.RIM and kind != Surface.RIDGE:
		return false
	# Reserve clear space around the facility pad.
	for side: Vector2i in [Vector2i.LEFT, Vector2i.RIGHT, Vector2i.UP, Vector2i.DOWN]:
		if surface_at(tile + side) >= Surface.PLATFORM:
			return false
	return true


func has_ore(tile: Vector2i, kind: int) -> bool:
	if kind != Surface.GROUND and kind != Surface.RIM and kind != Surface.RIDGE:
		return false
	# Scatter in global cells. A minimum grid spacing bounds prop density.
	if posmod(tile.x, 3) != 1 or posmod(tile.y, 3) != 1 or roll(tile, 5) % 13 != 0:
		return false
	var anchor := scenery_anchor(tile)
	return Vector2(anchor - tile).length_squared() >= 4.0 or not has_scenery(anchor)
