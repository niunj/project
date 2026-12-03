extends RefCounted
## Uses the same row order and faction IDs as the planet atlas in the asset guide.

const Catalog = preload("res://animation/world_asset_catalog.gd")

enum Biome { OCEAN, ICE, DOCK, INDUSTRY, QUARRY, LAVA, DUNES, TWILIGHT, CRATERS }

const SCENERY_ATLAS := "res://assets/terrain/planet-scenery.png"
const SCENERY_REGIONS := [
	Rect2(7, 81, 384, 269), Rect2(436, 55, 380, 293), Rect2(862, 107, 386, 241),
	Rect2(12, 493, 381, 257), Rect2(421, 493, 401, 250), Rect2(853, 469, 390, 285),
	Rect2(4, 943, 397, 224), Rect2(421, 928, 405, 239), Rect2(844, 947, 404, 225),
]

# The palette order matches TerrainGenerator.Surface.
const WORLDS := [
	{
		"biome": Biome.OCEAN, "seed": 143831, "sector": Vector2i(44, 37),
		"terrain": "海洋群岛 · 礁岸与海上停机坪",
		"palette": ["102d45", "2f6056", "baa881", "205f76", "42734c", "688b94", "a5def1"],
		"station": "repair-station", "ore": ["ore_t1", 1], "ore_name": "赤铜矿",
	},
	{
		"biome": Biome.ICE, "seed": 285793, "sector": Vector2i(50, 40),
		"terrain": "极地冰原 · 裂谷与科研站",
		"palette": ["172e4c", "93b3d0", "537caa", "26567d", "d4e3e6", "708eab", "b8efff"],
		"station": "navigation-beacon", "ore": ["ore_t3", 0], "ore_name": "霜晶",
	},
	{
		"biome": Biome.DOCK, "seed": 384113, "sector": Vector2i(42, 30),
		"terrain": "环带船坞 · 货运甲板与真空隔舱",
		"palette": ["0b1b33", "334e66", "38516b", "253447", "4f7180", "5b7c8b", "83f4ec"],
		"station": "hangar-gate", "ore": ["ore_t2", 7], "ore_name": "银脉矿",
	},
	{
		"biome": Biome.INDUSTRY, "seed": 430607, "sector": Vector2i(39, 30),
		"terrain": "环轨工厂 · 铜橙管汇与装卸场",
		"palette": ["1f242c", "424a50", "766555", "2c3038", "5c6060", "66615a", "f1b062"],
		"station": "power-relay", "ore": ["ore_t2", 3], "ore_name": "钛片矿",
	},
	{
		"biome": Biome.QUARRY, "seed": 570503, "sector": Vector2i(56, 43),
		"terrain": "阶梯矿坑 · 错层岩壁与回收设施",
		"palette": ["352635", "735042", "9b6b4d", "4f3441", "bd9067", "77645d", "ffc374"],
		"station": "salvage-crane", "ore": ["ore_t2", 9], "ore_name": "硬铱矿",
	},
	{
		"biome": Biome.LAVA, "seed": 688021, "sector": Vector2i(54, 39),
		"terrain": "黑岩熔谷 · 流动熔岩与耐热平台",
		"palette": ["251d2b", "47333d", "804633", "ca4924", "63434a", "645559", "ffc469"],
		"station": "power-relay", "ore": ["ore_t3", 5], "ore_name": "橙核矿",
	},
	{
		"biome": Biome.DUNES, "seed": 784727, "sector": Vector2i(54, 41),
		"terrain": "金色沙原 · 流沙纹与远航设施",
		"palette": ["48303f", "a77649", "c99c61", "6d4b42", "d8aa6b", "857460", "ffe39a"],
		"station": "hangar-gate", "ore": ["ore_t4", 4], "ore_name": "日冕晶",
	},
	{
		"biome": Biome.TWILIGHT, "seed": 892477, "sector": Vector2i(55, 40),
		"terrain": "晨昏分界 · 靛蓝夜坡与暖色峡谷",
		"palette": ["262637", "865c60", "605476", "292e51", "ab7562", "796377", "ffe28b"],
		"station": "navigation-beacon", "ore": ["ore_t4", 5], "ore_name": "相位晶",
	},
	{
		"biome": Biome.CRATERS, "seed": 984101, "sector": Vector2i(52, 40),
		"terrain": "淡砂观测区 · 环形撞击坑与紫色尘带",
		"palette": ["40334e", "a3958e", "806785", "4c3f62", "c3b0a1", "8c7c86", "e7bfff"],
		"station": "deep-space-observatory", "ore": ["ore_t4", 8], "ore_name": "极光心",
	},
]


static func planet_name(index: int) -> String:
	return Catalog.COLLECTIONS["planets"].items[index][0]


static func faction(index: int) -> int:
	return Catalog.item_faction("planets", index)


static func accent(index: int) -> Color:
	return Color(WORLDS[index].palette[-1])
