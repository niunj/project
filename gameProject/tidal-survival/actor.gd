extends Node3D

enum Kind { EXPLORER, CRAB, WISP, GUARDIAN }
enum Action { MOVE, WINDUP, CHARGE, RECOVER }

const EXPLORER_ART = preload("res://assets/explorer-sprite.png")
const EXPLORER_ART_BOUNDS := Rect2i(185, 11, 660, 1403)
const EXPLORER_SPRITE_HEIGHT := 72
const EXPLORER_WORLD_HEIGHT := 3.04
const EXPLORER_PADDING := 2
const ENEMY_PIXEL_SIZES := [0.134, 0.140, 0.157]
const PLAYER_RIM := Color("ffdfa3")
const PLAYER_OUTLINE_DIRECTIONS := [Vector2i.UP, Vector2i.LEFT, Vector2i.RIGHT, Vector2i.DOWN]
const PALETTE := {
	"x": Color("212522"), "o": Color("49392c"), "t": Color("488b7b"), "c": Color("96dbba"),
	"f": Color("f7ebbe"), "g": Color("738373"), "p": Color("b6ae90"),
	"r": Color("a63d39"), "a": Color("dc6855"), "i": Color("f3a570"),
	"b": Color("383b4d"), "v": Color("656591"), "z": Color("a7a9e6"),
}

const ENEMY_SPRITES := [
	[
		".......xxxxxx.......", ".....xxaiiiiaxx.....", "....xraaiiiiaarx....", "...xraaaaiiaaaaarx...",
		"...xraaraaararaax...", "..xxoraaoaaaoaroxx..", "..xorrooffoffoorrx..", "...xxrrrxxrrrxx.....",
		".xxrxoxorrroxoxrxx..", "xrroxxxoooooxxxorrx.", "xrrx..xooxoox..xrrx.", "xoox.xoxx.xxox.xoox.",
		".xx..xx.....xx..xx..",
	],
	[
		".......xx.......", "......xzzx......", ".....xzvvzx.....", "....xzvvvzxx....",
		"...xzvvvvvvzx...", "..xzvvccccvvzx..", "..xvvccffccvvx..", ".xzvvccffccvvzx.",
		".xzbvvccccvvbzx.", "..xxbvvvvvvbxx..", "...xbbbvvbbx....", "....xczvvbx.....",
		".....xczbx......", "......xx........", ".......x........",
	],
	[
		"..........xx...xx..........", ".........xpox.xgfx.........", "........xppox.xggfx........",
		"........xppgxxpgpfx........", "......xxgpppppppggxxx......", "....xxpppgpptgppggppgxx....",
		"...xpppgpgpfccgpgpgpppfx...", "..xppgggpgpcfcgpgpgggppfx..", "..xpggxxggpctgpggxxxgppgx..",
		"..xpgx..xgptcgpgx..xgppgx..", "..xggx..xggtggggx...xgpgx..", "...xxxxxxgggggggx....xgox..",
		"..xpgpgggppgppgggxxx.xgox..", "..xpgppgptcffctpgggpxxgox..", ".xpgpgpgptccccppgpgpgggox..",
		".xpgpgxxxgcttcgpgxxxgpgpgx.", ".xgggx..xpggggggox..xpgggx.", "..xxx...xgggppggox...xxxxx.",
		"........xpggoopgox.........", "........xpgx..xggx.........", ".......xppgx..xppgx........",
		".......xggox..xgpgox.......", ".......xxxxx..xxxxx........",
	],
]

static var textures: Dictionary = {}
static var night_explorer: ImageTexture
var kind: Kind
var hp: int
var max_hp: int
var speed: float
var damage: int
var location: Vector2
var velocity := Vector2.ZERO
var home: Vector2
var nocturnal := false
var attack_delay := 0.0
var stagger_time := 0.0
var action := Action.MOVE
var action_time := 0.0
var action_length := 0.0
var action_target := Vector2.ZERO
var action_direction := Vector2.ZERO
var charge_hit := false
var warning: MeshInstance3D
var path_clock := 0.0
var path := PackedVector2Array()
var path_index := 0
var path_target := Vector2.INF
var hit_time := 0.0
var pose_time := 0.0
var facing := Vector2(0.0, -1.0)
var sprite: Sprite3D
var shadow: MeshInstance3D
var night_marker: MeshInstance3D


func configure(role: Kind, at: Vector2, health: int, movement: float, attack: int, at_night := false) -> void:
	kind = role
	location = at
	home = at
	max_hp = health
	hp = health
	speed = movement
	damage = attack
	nocturnal = at_night
	var is_explorer := kind == Kind.EXPLORER
	if not textures.has(kind):
		if is_explorer:
			textures[kind] = _create_explorer_texture()
			night_explorer = _create_night_explorer(textures[kind])
		else:
			textures[kind] = _create_enemy_texture(ENEMY_SPRITES[kind - Kind.CRAB])
	var texture: Texture2D = textures[kind]
	sprite = Sprite3D.new()
	sprite.texture = texture
	sprite.centered = true
	sprite.offset = Vector2(0, _foot_offset())
	sprite.pixel_size = EXPLORER_WORLD_HEIGHT / EXPLORER_SPRITE_HEIGHT if is_explorer else ENEMY_PIXEL_SIZES[kind - Kind.CRAB]
	sprite.billboard = BaseMaterial3D.BILLBOARD_ENABLED
	sprite.texture_filter = BaseMaterial3D.TEXTURE_FILTER_NEAREST
	sprite.alpha_cut = SpriteBase3D.ALPHA_CUT_DISCARD
	add_child(sprite)

	var circle := CylinderMesh.new()
	circle.top_radius = [0.40, 0.56, 0.52, 0.76][kind]
	circle.bottom_radius = circle.top_radius
	circle.height = 0.015
	circle.radial_segments = 24
	circle.rings = 1
	shadow = MeshInstance3D.new()
	shadow.mesh = circle
	shadow.position.y = 0.020
	shadow.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	var shade := StandardMaterial3D.new()
	shade.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	shade.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	shade.albedo_color = Color(0.07, 0.09, 0.10, 0.33)
	shadow.material_override = shade
	add_child(shadow)
	if is_explorer:
		_create_night_marker()


func animate(delta: float, motion: Vector2, camera_right: Vector2, night: float, gesture := 0.0) -> void:
	var pace := clampf(motion.length(), 0.0, 1.0)
	pose_time += delta * lerpf(3.0, 16.0, pace)
	var lift := absf(sin(pose_time)) * lerpf(0.055, 0.16, pace)
	if kind == Kind.WISP:
		lift += 0.40 + sin(pose_time * 0.5) * 0.25
	var look := facing.dot(camera_right)
	var stride := motion.dot(camera_right) * (0.065 + sin(pose_time) * 0.035)
	sprite.offset.x = (stride + look * gesture) / sprite.pixel_size
	sprite.offset.y = _foot_offset() + (lift + gesture * 0.40) / sprite.pixel_size
	if absf(look) > 0.12:
		sprite.flip_h = look < 0.0
	hit_time = maxf(0.0, hit_time - delta)
	var tint := Color.WHITE
	if kind == Kind.EXPLORER:
		_update_explorer_lighting(night)
	else:
		tint = tint.lerp(Color("b4c3e4"), night * 0.58)
		if nocturnal:
			tint = tint.lerp(Color("ffa4a5"), 0.43)
		if action == Action.WINDUP:
			tint = tint.lerp(Color("ffe1a8"), 0.34)
	sprite.modulate = Color("fff0af") if hit_time > 0.0 else tint


func _foot_offset() -> float:
	var padding := EXPLORER_PADDING if kind == Kind.EXPLORER else 0
	return sprite.texture.get_height() * 0.5 - 0.5 - padding


func _update_explorer_lighting(night: float) -> void:
	var low_light := night >= 0.44
	var appearance: Texture2D = night_explorer if low_light else textures[Kind.EXPLORER]
	if sprite.texture != appearance:
		sprite.texture = appearance
		sprite.alpha_cut = SpriteBase3D.ALPHA_CUT_DISABLED if low_light else SpriteBase3D.ALPHA_CUT_DISCARD
		sprite.no_depth_test = low_light
		sprite.render_priority = 1 if low_light else 0
	var opacity := smoothstep(0.32, 0.91, night) * 0.82
	night_marker.visible = opacity > 0.0
	if night_marker.visible:
		var material := night_marker.material_override as StandardMaterial3D
		material.albedo_color = Color(PLAYER_RIM, opacity)


func _create_night_marker() -> void:
	var ring := TorusMesh.new()
	ring.inner_radius = 0.55
	ring.outer_radius = 0.62
	ring.rings = 32
	ring.ring_segments = 6
	var material := StandardMaterial3D.new()
	material.shading_mode = BaseMaterial3D.SHADING_MODE_UNSHADED
	material.transparency = BaseMaterial3D.TRANSPARENCY_ALPHA
	night_marker = MeshInstance3D.new()
	night_marker.mesh = ring
	night_marker.material_override = material
	night_marker.position.y = 0.04
	night_marker.cast_shadow = GeometryInstance3D.SHADOW_CASTING_SETTING_OFF
	add_child(night_marker)
	night_marker.hide()


func _create_explorer_texture() -> ImageTexture:
	var source := EXPLORER_ART.get_image().get_region(EXPLORER_ART_BOUNDS)
	var width := roundi(float(source.get_width()) / source.get_height() * EXPLORER_SPRITE_HEIGHT)
	source.resize(width, EXPLORER_SPRITE_HEIGHT, Image.INTERPOLATE_LANCZOS)
	var margin := Vector2i.ONE * EXPLORER_PADDING
	var size := source.get_size() + margin * 2
	var image := Image.create(size.x, size.y, false, Image.FORMAT_RGBA8)
	image.blit_rect(source, Rect2i(Vector2i.ZERO, source.get_size()), margin)
	return ImageTexture.create_from_image(image)


func _create_enemy_texture(rows: Array) -> ImageTexture:
	var width := 0
	for row: String in rows:
		width = maxi(width, row.length())
	var image := Image.create(width, rows.size(), false, Image.FORMAT_RGBA8)
	for y in rows.size():
		var row: String = rows[y]
		for x in row.length():
			if row[x] != ".":
				image.set_pixel(x, y, PALETTE[row[x]])
	return ImageTexture.create_from_image(image)


func _create_night_explorer(day_texture: ImageTexture) -> ImageTexture:
	var source := day_texture.get_image()
	var lit := source.duplicate() as Image
	for y in range(1, source.get_height() - 1):
		for x in range(1, source.get_width() - 1):
			var pixel := Vector2i(x, y)
			var color := source.get_pixelv(pixel)
			if color.a < 0.5:
				continue
			if color.get_luminance() > 0.20:
				lit.set_pixelv(pixel, color.lerp(PLAYER_RIM, 0.21))
			for direction: Vector2i in PLAYER_OUTLINE_DIRECTIONS:
				var edge := pixel + direction
				if source.get_pixelv(edge).a < 0.5:
					var shade := lerpf(0.0, 0.50, float(edge.y) / (source.get_height() - 1))
					lit.set_pixelv(edge, PLAYER_RIM.lerp(Color("c59663"), shade))
	return ImageTexture.create_from_image(lit)
