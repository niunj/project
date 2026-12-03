extends RefCounted
## Scene-independent raster generation. RGB is ground color, alpha selects a shader response.

const Terrain = preload("res://terrain/terrain_generator.gd")
const Surface = Terrain.Surface
const Biome = Terrain.Biome
const SUBDIVISIONS := 8
const PIXEL_SIZE := Terrain.TILE_PIXELS / SUBDIVISIONS
const SIDE := Terrain.CHUNK_TILES * SUBDIVISIONS
const BORDER := 3
const ELEVATION := [0, 2, 1, 0, 3, 4, 4]
const STILL := 255
const WATER := 64
const MOLTEN := 128
const FROST := 176
const DUST := 208


static func build(generator: Terrain, key: Vector2i) -> Image:
	return rasterize(generator, Rect2i(key * SIDE, Vector2i(SIDE, SIDE)))


static func rasterize(generator: Terrain, area: Rect2i) -> Image:
	var start := area.position - Vector2i.ONE * BORDER
	var padded := area.size + Vector2i.ONE * BORDER * 2
	var media := _media(generator, start, padded)
	var pixels := PackedByteArray()
	pixels.resize(area.size.x * area.size.y * 4)
	for y in area.size.y:
		for x in area.size.x:
			var at := area.position + Vector2i(x, y)
			var i := (y + BORDER) * padded.x + x + BORDER
			var tile := int(media[i])
			var ink := _texture(generator, tile, at)
			ink = _relief(generator.biome, ink, media, i, padded.x)
			var offset := (y * area.size.x + x) * 4
			pixels[offset] = ink.r8
			pixels[offset + 1] = ink.g8
			pixels[offset + 2] = ink.b8
			pixels[offset + 3] = _response(generator.biome, tile)
	return Image.create_from_data(area.size.x, area.size.y, false, Image.FORMAT_RGBA8, pixels)


static func _media(generator: Terrain, start: Vector2i, size: Vector2i) -> PackedByteArray:
	# Reuse the coarse lattice inside large uniform areas. Resample every material transition.
	var corner := start - Vector2i(posmod(start.x, 2), posmod(start.y, 2))
	var coarse_size := Vector2i(ceili((start.x + size.x - corner.x) * 0.5) + 1,
		ceili((start.y + size.y - corner.y) * 0.5) + 1)
	var coarse := PackedByteArray()
	coarse.resize(coarse_size.x * coarse_size.y)
	for y in coarse_size.y:
		for x in coarse_size.x:
			coarse[y * coarse_size.x + x] = _sample(generator, corner + Vector2i(x, y) * 2)
	var refine := PackedByteArray()
	refine.resize(size.x * size.y)
	var offset := start - corner
	for y in size.y:
		var cy := (offset.y + y) >> 1
		for x in size.x:
			var cx := (offset.x + x) >> 1
			var i := cy * coarse_size.x + cx
			var value := coarse[i]
			if value != coarse[i + 1] or value != coarse[i + coarse_size.x] or value != coarse[i + coarse_size.x + 1]:
				value = _sample(generator, start + Vector2i(x, y))
			refine[y * size.x + x] = value
	return refine


static func _sample(generator: Terrain, at: Vector2i) -> int:
	return generator.sample((Vector2(at) + Vector2(0.5, 0.5)) / SUBDIVISIONS)


static func _relief(biome: int, ink: Color, media: PackedByteArray, index: int, stride: int) -> Color:
	var tile: int = media[index]
	var north: int = media[index - stride]
	var south: int = media[index + stride]
	var level: int = ELEVATION[tile]
	var north_height: int = ELEVATION[north]
	var south_height: int = ELEVATION[south]
	if biome == Biome.OCEAN and tile == Surface.HAZARD and north == Surface.RIM:
		return ink.lerp(Color("b2dde0"), 0.51)
	if level > south_height:
		return ink.darkened(0.30)
	if level > ELEVATION[media[index + stride * 2]]:
		return ink.darkened(0.18)
	if level > north_height or level > ELEVATION[media[index - 1]]:
		return ink.lightened(0.18)
	if level > ELEVATION[media[index - stride * 2]]:
		return ink.lightened(0.08)
	if biome != Biome.OCEAN and (north_height > level + 1 or ELEVATION[media[index - stride * 3]] > level + 2):
		return ink.darkened(0.14)
	if level > ELEVATION[media[index + 1]]:
		return ink.darkened(0.16)
	return ink


static func _texture(generator: Terrain, tile: int, at: Vector2i) -> Color:
	var base: Color = generator.colors[tile]
	var accent: Color = generator.colors[Surface.INLAY]
	var grain := generator.roll(at, 82)
	var grit := float(grain % 7) * 0.004
	# Fine speckles are subordinate to the wider, coherent patch shapes.
	var wash := sin(float(at.x) * 0.038 + sin(float(at.y) * 0.027) * 2.1) * 0.042
	base = base.lerp(Color.WHITE, grit + wash) if grit + wash > 0.0 else base.darkened(-(grit + wash))
	if tile == Surface.INLAY:
		return base.lerp(generator.colors[Surface.PLATFORM], 0.55 if grain % 9 == 0 else 0.24)
	if tile == Surface.PLATFORM or generator.is_built() and tile != Surface.ABYSS:
		var trim := posmod(at.y, 26) == 0 or posmod(at.x, 46) == 0
		return base.darkened(0.18) if trim else base
	if tile == Surface.ABYSS and generator.biome == Biome.DOCK:
		return base.lightened(0.44) if grain % 379 == 0 else base

	match generator.biome:
		Biome.OCEAN:
			if tile == Surface.ABYSS or tile == Surface.HAZARD:
				var streak := sin(float(at.x) * 0.064 + sin(float(at.y) * 0.25) * 1.6)
				if streak > 0.82 and posmod(at.x + at.y, 25) < 15:
					return base.lerp(accent, 0.12)
			elif tile == Surface.RIDGE and grain % 31 == 0:
				return base.darkened(0.27)
		Biome.ICE:
			if tile != Surface.HAZARD and posmod(at.x + at.y * 3, 59) <= 2 and grain % 7 < 5:
				return base.lerp(Color("e7f9ff"), 0.25)
		Biome.LAVA:
			if tile == Surface.HAZARD:
				var flow := sin(float(at.y) * 0.39 + sin(float(at.x) * 0.12) * 2.2)
				var hot := pow((flow + 1.0) * 0.5, 1.8)
				return base.lerp(Color("ffe07e"), hot * 0.60)
		Biome.DUNES, Biome.CRATERS:
			var ripple := sin(float(at.x) * 0.071 + float(at.y) * 0.32 + sin(float(at.x) * 0.035) * 1.7)
			if ripple > 0.86 and grain % 8 != 0:
				return base.lerp(accent, 0.16)
		_:
			if grain % 23 == 0:
				return base.darkened(0.14)
	return base


static func _response(biome: int, tile: int) -> int:
	if biome == Biome.OCEAN and (tile == Surface.HAZARD or tile == Surface.ABYSS):
		return WATER
	if biome == Biome.LAVA and tile == Surface.HAZARD:
		return MOLTEN
	if biome == Biome.ICE and (tile == Surface.RIDGE or tile == Surface.RIM):
		return FROST
	if (biome == Biome.DUNES or biome == Biome.CRATERS) and (tile == Surface.GROUND or tile == Surface.RIDGE):
		return DUST
	return STILL
