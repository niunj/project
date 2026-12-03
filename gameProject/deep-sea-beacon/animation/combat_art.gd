extends RefCounted
## Source rectangles and foot anchors are measured from the original atlas PNGs.

const SHEETS := {
	"frost_open": ["res://assets/combat/cockpits-open.png", [
		[Rect2(132, 11, 538, 690), Vector2(269, 682)],
	]],
	"rampart_open": ["res://assets/combat/cockpits-open.png", [
		[Rect2(770, 70, 636, 595), Vector2(318, 587)],
	]],
	"whale_open": ["res://assets/combat/cockpits-open.png", [
		[Rect2(1471, 107, 677, 521), Vector2(338, 513)],
	]],
	"boss": ["res://assets/combat/boss-keyposes.png", [
		[Rect2(61, 10, 478, 548), Vector2(178, 540)],
		[Rect2(623, 71, 623, 486), Vector2(231, 478)],
		[Rect2(43, 625, 498, 589), Vector2(303, 581)],
		[Rect2(611, 660, 619, 552), Vector2(229, 544)],
	]],
	"lu": ["res://assets/combat/pilots-keyposes.png", [
		[Rect2(64, 4, 199, 331), Vector2(125, 323)],
		[Rect2(395, 18, 286, 317), Vector2(168, 309)],
		[Rect2(751, 71, 335, 250), Vector2(181, 242)],
		[Rect2(1148, 64, 232, 265), Vector2(107, 257)],
	]],
	"he": ["res://assets/combat/pilots-keyposes.png", [
		[Rect2(52, 362, 234, 338), Vector2(147, 330)],
		[Rect2(383, 380, 252, 320), Vector2(93, 312)],
		[Rect2(724, 396, 323, 295), Vector2(194, 287)],
		[Rect2(1148, 362, 240, 338), Vector2(151, 330)],
	]],
	"cen": ["res://assets/combat/pilots-keyposes.png", [
		[Rect2(83, 725, 174, 350), Vector2(105, 342)],
		[Rect2(417, 730, 243, 345), Vector2(124, 337)],
		[Rect2(783, 770, 260, 301), Vector2(154, 293)],
		[Rect2(1170, 725, 172, 350), Vector2(101, 342)],
	]],
	"frost": ["res://assets/mechs/frost-falcon/motion-keyframes.png", [
		[Rect2(131, 30, 292, 371), Vector2(161, 363)],
		[Rect2(561, 27, 290, 362), Vector2(136, 354)],
		[Rect2(1005, 29, 268, 369), Vector2(169, 361)],
		[Rect2(1397, 32, 359, 370), Vector2(177, 362)],
		[Rect2(85, 511, 320, 321), Vector2(118, 313)],
		[Rect2(465, 488, 386, 335), Vector2(143, 327)],
		[Rect2(930, 499, 379, 332), Vector2(212, 324)],
		[Rect2(1384, 477, 321, 359), Vector2(176, 351)],
	]],
	"rampart": ["res://assets/mechs/iron-rampart/motion-keyframes.png", [
		[Rect2(84, 51, 342, 343), Vector2(127, 335)],
		[Rect2(497, 65, 351, 335), Vector2(160, 327)],
		[Rect2(936, 55, 353, 346), Vector2(178, 338)],
		[Rect2(1341, 61, 355, 329), Vector2(152, 321)],
		[Rect2(63, 495, 359, 338), Vector2(133, 330)],
		[Rect2(480, 513, 367, 320), Vector2(136, 312)],
		[Rect2(907, 508, 410, 326), Vector2(152, 318)],
		[Rect2(1378, 495, 350, 339), Vector2(130, 331)],
	]],
	"whale": ["res://assets/mechs/arc-whale/motion-keyframes.png", [
		[Rect2(58, 100, 368, 244), Vector2(184, 236)],
		[Rect2(501, 107, 364, 269), Vector2(182, 261)],
		[Rect2(932, 94, 373, 236), Vector2(187, 228)],
		[Rect2(1362, 99, 393, 236), Vector2(197, 228)],
		[Rect2(35, 536, 391, 261), Vector2(196, 253)],
		[Rect2(483, 539, 375, 259), Vector2(188, 251)],
		[Rect2(908, 530, 409, 312), Vector2(205, 304)],
		[Rect2(1374, 536, 370, 246), Vector2(185, 238)],
	]],
}

const STILL := {
	"guard": ["res://assets/mech-atlas.png", Rect2(833, 94, 497, 523)],
	"drone": ["res://assets/mech-atlas.png", Rect2(1645, 272, 328, 295)],
	"terminal": ["res://assets/buildings/navigation-beacon.tres"],
	"scout": ["res://assets/ships/fleets/dawn-fleet/scout.tres"],
	"escort": ["res://assets/ships/fleets/dawn-fleet/escort.tres"],
	"capital": ["res://assets/ships/fleets/corona-fleet/flagship.tres"],
	"crown_escort": ["res://assets/ships/fleets/corona-fleet/escort.tres"],
	"foundry": ["res://assets/ships/fleets/rail-foundry-fleet/escort.tres"],
	"transport": ["res://assets/ships/spine-freighter.tres"],
	"hostile": ["res://assets/ships/fleets/nightfall-fleet/escort.tres"],
}


static func load_actor(id: String) -> Dictionary:
	var poses: Array = []
	var height := 1.0
	if SHEETS.has(id):
		var sheet: Array = SHEETS[id]
		var source: Texture2D = load(sheet[0])
		for item: Array in sheet[1]:
			var texture := _region(source, item[0])
			poses.append([texture, item[1]])
			height = maxf(height, texture.get_height())
	else:
		var still: Array = STILL[id]
		var texture: Texture2D = load(still[0])
		if still.size() > 1:
			texture = _region(texture, still[1])
		poses.append([texture, texture.get_size() * Vector2(0.5, 0.92)])
		height = texture.get_height()
	return {"poses": poses, "height": height}


static func _region(atlas: Texture2D, region: Rect2) -> AtlasTexture:
	var result := AtlasTexture.new()
	result.atlas = atlas
	result.region = region
	result.filter_clip = true
	return result


static func draw_pose(canvas: Node2D, art: Dictionary, pose_index: int, foot: Vector2,
	height: float, tint: Color = Color.WHITE, shadow: bool = false, face_left: bool = false) -> void:
	var at := (foot * 0.5).round() * 2.0
	if shadow:
		canvas.draw_set_transform(at, 0.0, Vector2(1.0, 0.28))
		canvas.draw_circle(Vector2.ZERO, clampf(height * 0.28, 15.0, 55.0), Color("080c1694"))
	var pose: Array = art.poses[pose_index]
	var texture: Texture2D = pose[0]
	var ratio := height / float(art.height)
	canvas.draw_set_transform(at, 0.0, Vector2(-1.0 if face_left else 1.0, 1.0))
	canvas.draw_texture_rect(texture, Rect2(-pose[1] * ratio, texture.get_size() * ratio), false, tint)
	canvas.draw_set_transform(Vector2.ZERO)
