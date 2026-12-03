extends RefCounted
## Shared atlas regions and motion profiles. Items follow the concept sheets' reading order.
## Rows store the name, profile, pixel region, color and optional emitter UV or standalone source path.

enum Motion {
	STONE, VEIN, CRYSTAL, WARP,
	BUBBLES, FAN, PURIFY, GAUGE, SPRAY, STATUS, SCAN, TOOL,
	THRUST, SHIELD, BEACON, TETHER, CORE, RADAR, PLANET, STILL,
	MECH_EVOLUTION, MECH_ACTION, MECH_IDLE,
	BREATH, GLIDE, SPORES,
}

enum Race { ALL, HUMAN, INSECT }
enum Faction { ALL, COMMON, AZURE, FOUNDRY, CROWN, CRIMSON, MOSS }

const RACES := ["全部种族", "人类", "虫族"]
const FACTIONS := ["全部国别／势力", "人类通用", "苍穹帝国", "铸环帝国", "曜冠帝国", "绯巢母群", "苔脉母群"]
const RACE_BY_FACTION := [
	Race.ALL, Race.HUMAN, Race.HUMAN, Race.HUMAN, Race.HUMAN, Race.INSECT, Race.INSECT,
]
const ATLAS_DIR := "res://assets/world-concepts/"

const COLLECTIONS := {
	"ore_t1": {
		"title": "T1 常见矿", "atlas": "ore-t1", "columns": 5,
		"items": [
			["灰铁矿", Motion.STONE, Rect2i(62, 62, 300, 284), Color("9ab7cc")],
			["赤铜矿", Motion.STONE, Rect2i(451, 67, 302, 277), Color("eaa373")],
			["铝岩", Motion.STONE, Rect2i(838, 59, 307, 288), Color("d5e5f4")],
			["碳晶矿", Motion.STONE, Rect2i(1230, 59, 307, 285), Color("a9c0dd")],
			["钨砂", Motion.STONE, Rect2i(1621, 63, 301, 279), Color("eec978")],
			["镍块", Motion.STONE, Rect2i(58, 449, 299, 268), Color("c2d39a")],
			["硅晶石", Motion.STONE, Rect2i(468, 452, 264, 272), Color("e6f7f3")],
			["磷辉石", Motion.STONE, Rect2i(837, 457, 308, 268), Color("8de1f1")],
			["锌层矿", Motion.STONE, Rect2i(1230, 464, 307, 250), Color("b0cbdf")],
			["锡脉矿", Motion.STONE, Rect2i(1626, 452, 300, 272), Color("e5c194")],
		],
	},
	"ore_t2": {
		"title": "T2 工业矿", "atlas": "ore-t2", "columns": 5,
		"items": [
			["蓝脉铁矿", Motion.VEIN, Rect2i(62, 68, 285, 268), Color("55baff")],
			["琥珀导能晶", Motion.VEIN, Rect2i(451, 67, 299, 272), Color("ffc76d")],
			["陨铁", Motion.STONE, Rect2i(848, 71, 285, 268), Color("e0eefc")],
			["钛片矿", Motion.VEIN, Rect2i(1235, 84, 299, 252), Color("8bc2ef")],
			["磁弧矿", Motion.VEIN, Rect2i(1635, 68, 285, 274), Color("48e4d1")],
			["镜铬矿", Motion.STONE, Rect2i(61, 457, 286, 275), Color("e1f9ff")],
			["锰晶矿", Motion.VEIN, Rect2i(451, 466, 289, 266), Color("da9ffa")],
			["银脉矿", Motion.VEIN, Rect2i(846, 467, 289, 265), Color("cadfff")],
			["钴星矿", Motion.VEIN, Rect2i(1246, 467, 283, 265), Color("7299ff")],
			["硬铱矿", Motion.STONE, Rect2i(1635, 467, 291, 265), Color("dbd4ef")],
		],
	},
	"ore_t3": {
		"title": "T3 稀有矿", "atlas": "ore-t3", "columns": 5,
		"items": [
			["霜晶", Motion.CRYSTAL, Rect2i(64, 25, 261, 337), Color("9fecff")],
			["紫晶黑矿", Motion.CRYSTAL, Rect2i(457, 51, 297, 300), Color("c480ff")],
			["双曜晶", Motion.CRYSTAL, Rect2i(842, 45, 281, 311), Color("f298eb")],
			["月纹矿", Motion.CRYSTAL, Rect2i(1229, 73, 297, 280), Color("ffe6a9")],
			["棱光矿", Motion.CRYSTAL, Rect2i(1621, 72, 309, 284), Color("c4f787")],
			["橙核矿", Motion.CRYSTAL, Rect2i(50, 450, 307, 296), Color("ffaf65")],
			["虹辉矿", Motion.CRYSTAL, Rect2i(457, 450, 287, 290), Color("9fdfff")],
			["幽蓝尖晶", Motion.CRYSTAL, Rect2i(832, 439, 287, 297), Color("70a8ff")],
			["裂隙石", Motion.CRYSTAL, Rect2i(1229, 455, 297, 287), Color("d5a5ff")],
			["金丝矿", Motion.CRYSTAL, Rect2i(1621, 455, 309, 289), Color("ffce78")],
		],
	},
	"ore_t4": {
		"title": "T4 异星矿", "atlas": "ore-t4", "columns": 5,
		"items": [
			["折跃晶", Motion.WARP, Rect2i(73, 33, 253, 318), Color("9ea4ff")],
			["黑日矿", Motion.WARP, Rect2i(460, 77, 271, 260), Color("ffc867")],
			["零重碎晶", Motion.WARP, Rect2i(849, 61, 275, 287), Color("62f0dd")],
			["脉冲星髓", Motion.WARP, Rect2i(1254, 60, 265, 284), Color("f883df")],
			["日冕晶", Motion.WARP, Rect2i(1644, 61, 279, 293), Color("ffbe60")],
			["相位晶", Motion.WARP, Rect2i(58, 451, 272, 291), Color("b3a4ff")],
			["星环矿", Motion.WARP, Rect2i(450, 454, 290, 282), Color("86c8ff")],
			["量子霜矿", Motion.WARP, Rect2i(857, 458, 267, 278), Color("e4b7ff")],
			["极光心", Motion.WARP, Rect2i(1240, 443, 283, 300), Color("7ef7df")],
			["虚空棱晶", Motion.WARP, Rect2i(1648, 459, 284, 280), Color("cb8bff")],
		],
	},
	"ore_studies": {
		"title": "早期矿物", "atlas": "human-mineral-study", "columns": 3,
		"items": [
			["蓝脉矿", Motion.VEIN, Rect2i(66, 83, 385, 371), Color("5fb9ff")],
			["琥珀晶", Motion.CRYSTAL, Rect2i(589, 54, 346, 412), Color("ffcc72")],
			["紫晶黑矿", Motion.CRYSTAL, Rect2i(1094, 81, 375, 376), Color("d886ff")],
			["霜晶", Motion.CRYSTAL, Rect2i(81, 545, 344, 426), Color("a8efff")],
			["陨铁", Motion.STONE, Rect2i(558, 584, 402, 373), Color("e1e9ff")],
			["铜脉原矿", Motion.STONE, Rect2i(1076, 578, 382, 381), Color("f7a978")],
		],
	},
	"protection": {
		"title": "净化与防护", "atlas": "gear-protection", "columns": 5,
		"items": [
			["净化药剂", Motion.BUBBLES, Rect2i(153, 52, 174, 304), Color("6cffee"), Vector2(0.49, 0.59)],
			["防护滤芯", Motion.FAN, Rect2i(497, 80, 262, 263), Color("78cfff"), Vector2(0.47, 0.25)],
			["便携净化器", Motion.PURIFY, Rect2i(862, 52, 258, 307), Color("6bf9f3"), Vector2(0.61, 0.82)],
			["应急供氧罐", Motion.GAUGE, Rect2i(1238, 64, 280, 284), Color("9be9ff"), Vector2(0.67, 0.24)],
			["消污喷器", Motion.SPRAY, Rect2i(1638, 76, 262, 261), Color("87fff1"), Vector2(0.11, 0.46)],
			["隔离采样盒", Motion.STATUS, Rect2i(91, 462, 289, 247), Color("ffd086"), Vector2(0.45, 0.28)],
			["净化中继电池", Motion.STATUS, Rect2i(533, 435, 179, 300), Color("71eaff"), Vector2(0.61, 0.46)],
			["密封面罩", Motion.SCAN, Rect2i(855, 450, 275, 270), Color("84ddff"), Vector2(0.48, 0.43)],
			["辐射警示牌", Motion.BEACON, Rect2i(1256, 455, 238, 250), Color("ffc265"), Vector2(0.49, 0.62)],
			["气密补漏包", Motion.SHIELD, Rect2i(1626, 478, 274, 219), Color("91e5ff"), Vector2(0.55, 0.62)],
		],
	},
	"maintenance": {
		"title": "维修与支援", "atlas": "gear-maintenance", "columns": 5,
		"items": [
			["维修工具箱", Motion.STATUS, Rect2i(74, 62, 305, 284), Color("79e9ff"), Vector2(0.55, 0.59)],
			["应急装甲板", Motion.STONE, Rect2i(482, 56, 280, 290), Color("b3d5ff")],
			["工业焊枪", Motion.TOOL, Rect2i(853, 56, 278, 281), Color("ffbf71"), Vector2(0.10, 0.41)],
			["冷却盒", Motion.STATUS, Rect2i(1229, 93, 320, 226), Color("90edff"), Vector2(0.65, 0.60)],
			["动力电芯", Motion.STATUS, Rect2i(1699, 37, 169, 322), Color("72d8ff"), Vector2(0.50, 0.52)],
			["推进喷口模块", Motion.THRUST, Rect2i(61, 454, 316, 271), Color("76caff"), Vector2(0.22, 0.62)],
			["护盾投影器", Motion.SHIELD, Rect2i(462, 447, 298, 282), Color("9bd7ff"), Vector2(0.51, 0.31)],
			["模块化机械爪", Motion.TOOL, Rect2i(846, 446, 295, 291), Color("ffd28c"), Vector2(0.48, 0.83)],
			["多用途光切器", Motion.TOOL, Rect2i(1226, 472, 320, 232), Color("fff0a3"), Vector2(0.09, 0.80)],
			["救援信标", Motion.BEACON, Rect2i(1624, 442, 306, 299), Color("ff9564"), Vector2(0.63, 0.56)],
		],
	},
	"exploration": {
		"title": "勘探与进化", "atlas": "gear-exploration", "columns": 5,
		"items": [
			["航路数据模块", Motion.SCAN, Rect2i(65, 113, 277, 211), Color("88d8ff"), Vector2(0.51, 0.50)],
			["舰坞通行卡", Motion.SCAN, Rect2i(470, 109, 276, 219), Color("87e5ff"), Vector2(0.51, 0.52)],
			["矿脉探测器", Motion.RADAR, Rect2i(849, 80, 267, 271), Color("81f4cb"), Vector2(0.38, 0.28)],
			["航道浮标", Motion.BEACON, Rect2i(1259, 88, 228, 244), Color("ffaf66"), Vector2(0.49, 0.55)],
			["回收牵引锚", Motion.TETHER, Rect2i(1616, 104, 312, 241), Color("ffc883"), Vector2(0.28, 0.56)],
			["折跃导航晶", Motion.CRYSTAL, Rect2i(90, 461, 243, 258), Color("c58cff")],
			["指挥通信模块", Motion.RADAR, Rect2i(476, 445, 254, 280), Color("86d5ff"), Vector2(0.61, 0.25)],
			["二型进化核心", Motion.CORE, Rect2i(864, 486, 252, 226), Color("ffab54"), Vector2(0.50, 0.42)],
			["三型进化核心", Motion.CORE, Rect2i(1234, 454, 278, 271), Color("ffdf84"), Vector2(0.50, 0.46)],
			["行星扫描卫星", Motion.RADAR, Rect2i(1600, 453, 333, 259), Color("9adcff"), Vector2(0.66, 0.22)],
		],
	},
	"survival": {
		"title": "早期生存道具", "atlas": "human-survival-gear", "columns": 3,
		"items": [
			["净化药剂原型", Motion.BUBBLES, Rect2i(148, 47, 236, 437), Color("71fff0"), Vector2(0.46, 0.57)],
			["防护滤芯原型", Motion.FAN, Rect2i(592, 104, 342, 364), Color("75ceff"), Vector2(0.50, 0.24)],
			["应急物资箱", Motion.STATUS, Rect2i(1062, 119, 427, 355), Color("9deaff"), Vector2(0.67, 0.67)],
			["便携净化器原型", Motion.PURIFY, Rect2i(86, 556, 360, 428), Color("78f5f1"), Vector2(0.61, 0.86)],
			["应急供氧罐原型", Motion.GAUGE, Rect2i(564, 559, 384, 389), Color("9ceaff"), Vector2(0.66, 0.25)],
			["航路模块原型", Motion.SCAN, Rect2i(1072, 640, 411, 287), Color("81d6ff"), Vector2(0.55, 0.48)],
		],
	},
	"planets": {
		"title": "帝国星球", "atlas": "human-nine-worlds", "columns": 3,
		"factions": [
			Faction.AZURE, Faction.AZURE, Faction.AZURE,
			Faction.FOUNDRY, Faction.FOUNDRY, Faction.FOUNDRY,
			Faction.CROWN, Faction.CROWN, Faction.CROWN,
		],
		"items": [
			["蓝庭星", Motion.PLANET, Rect2i(59, 62, 334, 339), Color("7de9ff")],
			["霜镜星", Motion.PLANET, Rect2i(453, 62, 338, 339), Color("b9e3ff")],
			["天桥星", Motion.PLANET, Rect2i(845, 63, 357, 338), Color("6de5e9")],
			["熔环星", Motion.PLANET, Rect2i(53, 448, 349, 345), Color("ffc376")],
			["碎环矿星", Motion.PLANET, Rect2i(454, 449, 337, 344), Color("ffb281")],
			["赤炉星", Motion.PLANET, Rect2i(848, 449, 352, 347), Color("ff9279")],
			["日冕星", Motion.PLANET, Rect2i(47, 838, 349, 354), Color("ffca72")],
			["暮线星", Motion.PLANET, Rect2i(448, 838, 348, 354), Color("9da8ff")],
			["曜砂星", Motion.PLANET, Rect2i(848, 838, 354, 354), Color("c9b9fd")],
		],
	},
	"planet_studies": {
		"title": "早期星球", "atlas": "human-four-worlds", "columns": 2,
		"items": [
			["环轨工业世界", Motion.PLANET, Rect2i(42, 40, 563, 525), Color("9cd3ff")],
			["海洋殖居世界", Motion.PLANET, Rect2i(658, 40, 528, 528), Color("70edce")],
			["阶梯矿业世界", Motion.PLANET, Rect2i(53, 647, 536, 549), Color("ffbe8b")],
			["极地科考世界", Motion.PLANET, Rect2i(652, 644, 539, 552), Color("b8e9ff")],
		],
	},
	"empires": {
		"title": "三大帝国", "atlas": "human-empire-emblems", "columns": 3,
		"factions": [Faction.AZURE, Faction.FOUNDRY, Faction.CROWN],
		"items": [
			["苍穹帝国", Motion.STILL, Rect2i(98, 109, 567, 508), Color("86f4ff")],
			["铸环帝国", Motion.STILL, Rect2i(849, 99, 471, 529), Color("ffad6a")],
			["曜冠帝国", Motion.STILL, Rect2i(1561, 75, 474, 577), Color("ffdb7c")],
		],
	},
	"broods": {
		"title": "两大虫族", "atlas": "insect-faction-emblems", "columns": 2,
		"factions": [Faction.CRIMSON, Faction.MOSS],
		"items": [
			["绯巢母群", Motion.STILL, Rect2i(76, 105, 736, 694), Color("ff9259")],
			["苔脉母群", Motion.STILL, Rect2i(952, 122, 759, 693), Color("c6ee82")],
		],
	},
	"mechs": {
		"title": "机体进化", "columns": 3, "frames": Vector2i(3, 1),
		"items": [
			["霜隼", Motion.MECH_EVOLUTION, Rect2i(0, 0, 724, 724), Color("8ce8ff"), "res://assets/mechs/frost-falcon/evolution-v2.png"],
			["玄垒", Motion.MECH_EVOLUTION, Rect2i(0, 0, 724, 724), Color("e4c777"), "res://assets/mechs/iron-rampart/evolution-v2.png"],
			["弧鲸", Motion.MECH_EVOLUTION, Rect2i(0, 0, 724, 724), Color("b8a5ff"), "res://assets/mechs/arc-whale/evolution-v2.png"],
			["绯螳", Motion.MECH_EVOLUTION, Rect2i(0, 0, 724, 724), Color("ff9170"), "res://assets/mechs/scarlet-mantis/evolution.png"],
			["镜蛛", Motion.MECH_EVOLUTION, Rect2i(0, 0, 724, 724), Color("c1ed94"), "res://assets/mechs/mirror-spider/evolution.png"],
			["蚀日", Motion.MECH_EVOLUTION, Rect2i(0, 0, 724, 724), Color("ffd169"), "res://assets/mechs/eclipse/evolution.png"],
			["链蛇", Motion.MECH_EVOLUTION, Rect2i(0, 0, 724, 724), Color("90f0dd"), "res://assets/mechs/chain-serpent/evolution.png"],
			["烬炉", Motion.MECH_EVOLUTION, Rect2i(0, 0, 724, 724), Color("ffb575"), "res://assets/mechs/cinder-forge/evolution.png"],
			["孤峰", Motion.MECH_EVOLUTION, Rect2i(0, 0, 724, 724), Color("fa9de4"), "res://assets/mechs/lone-peak/evolution.png"],
		],
	},
	"mech_actions": {
		"title": "动作与技能", "columns": 3, "frames": Vector2i(4, 2),
		"items": [
			["霜隼 · 折线突刺", Motion.MECH_ACTION, Rect2i(0, 0, 443, 443), Color("8ce8ff"), "res://assets/mechs/frost-falcon/motion-keyframes.png"],
			["玄垒 · 壁垒反击", Motion.MECH_ACTION, Rect2i(0, 0, 443, 443), Color("e4c777"), "res://assets/mechs/iron-rampart/motion-keyframes.png"],
			["弧鲸 · 脉冲阵列", Motion.MECH_ACTION, Rect2i(0, 0, 443, 443), Color("b8a5ff"), "res://assets/mechs/arc-whale/motion-keyframes.png"],
		],
	},
	"mech_v1": {
		"title": "初版进化", "columns": 3, "frames": Vector2i(3, 1),
		"items": [
			["霜隼初版", Motion.MECH_EVOLUTION, Rect2i(0, 0, 724, 724), Color("8ce8ff"), "res://assets/mechs/frost-falcon/evolution.png"],
			["玄垒初版", Motion.MECH_EVOLUTION, Rect2i(0, 0, 724, 724), Color("e4c777"), "res://assets/mechs/iron-rampart/evolution.png"],
			["弧鲸初版", Motion.MECH_EVOLUTION, Rect2i(0, 0, 724, 724), Color("b8a5ff"), "res://assets/mechs/arc-whale/evolution.png"],
		],
	},
	"mech_studies": {
		"title": "早期机体", "columns": 4,
		"items": [
			["维修机甲", Motion.MECH_IDLE, Rect2i(106, 182, 542, 422), Color("90f0dd"), "res://assets/mech-atlas.png"],
			["重型守卫", Motion.MECH_IDLE, Rect2i(833, 94, 497, 523), Color("ffb575"), "res://assets/mech-atlas.png"],
			["巡逻机", Motion.MECH_IDLE, Rect2i(1645, 272, 328, 295), Color("ffb575"), "res://assets/mech-atlas.png"],
			["霜隼原型", Motion.MECH_IDLE, Rect2i(360, 90, 840, 858), Color("8ce8ff"), "res://assets/frost-falcon-mech.png"],
		],
	},
	"crimson_units": {
		"title": "绯巢进化", "atlas_path": "res://assets/broods/organic/crimson-evolution.png", "columns": 3,
		"factions": [Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON],
		"items": [
			["赤钳卫", Motion.BREATH, Rect2i(22, 126, 315, 274), Color("ffb76b")],
			["裂甲钳卫", Motion.SHIELD, Rect2i(409, 69, 437, 352), Color("ffb76b")],
			["巢垒钳王", Motion.SHIELD, Rect2i(889, 1, 637, 437), Color("ffb76b")],
			["燧翼", Motion.GLIDE, Rect2i(22, 545, 343, 277), Color("ffb76b")],
			["绯刃燧翼", Motion.GLIDE, Rect2i(365, 514, 523, 441), Color("ffb76b")],
			["熔冠燧翼", Motion.GLIDE, Rect2i(888, 477, 641, 539), Color("ffb76b")],
		],
	},
	"moss_units": {
		"title": "苔脉进化", "atlas_path": "res://assets/broods/organic/moss-evolution.png", "columns": 3,
		"factions": [Faction.MOSS, Faction.MOSS, Faction.MOSS, Faction.MOSS, Faction.MOSS, Faction.MOSS],
		"items": [
			["苔针", Motion.BREATH, Rect2i(65, 159, 298, 264), Color("a8efbf")],
			["双枝苔针", Motion.BEACON, Rect2i(515, 41, 392, 388), Color("a8efbf")],
			["三叉苔针", Motion.BEACON, Rect2i(1045, 0, 450, 436), Color("a8efbf")],
			["脉灯", Motion.GLIDE, Rect2i(44, 554, 349, 321), Color("a8efbf")],
			["叶阵脉灯", Motion.BEACON, Rect2i(476, 491, 399, 460), Color("a8efbf")],
			["冠叶脉灯", Motion.SPORES, Rect2i(939, 457, 588, 547), Color("a8efbf")],
		],
	},
	"brood_troops": {
		"title": "虫族作战单位", "atlas_path": "res://assets/broods/organic/brood-troops.png", "columns": 4,
		"factions": [Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.MOSS, Faction.MOSS, Faction.MOSS, Faction.MOSS],
		"items": [
			["赤壳斥候", Motion.BREATH, Rect2i(53, 126, 324, 263), Color("ffb76b")],
			["钳甲工兵", Motion.BREATH, Rect2i(464, 86, 391, 323), Color("ffb76b")],
			["盾壳近卫", Motion.SHIELD, Rect2i(903, 83, 394, 328), Color("ffb76b")],
			["琥珀哨虫", Motion.GLIDE, Rect2i(1348, 80, 398, 300), Color("ffb76b")],
			["苔针侦虫", Motion.BREATH, Rect2i(49, 523, 336, 289), Color("a8efbf")],
			["根须织工", Motion.TETHER, Rect2i(463, 498, 379, 329), Color("a8efbf"), Vector2(0.78, 0.71)],
			["叶甲掩护虫", Motion.SHIELD, Rect2i(888, 536, 426, 286), Color("a8efbf")],
			["脉纹浮哨", Motion.GLIDE, Rect2i(1350, 522, 396, 301), Color("a8efbf")],
		],
	},
	"brood_ships": {
		"title": "虫族飞船", "atlas_path": "res://assets/broods/organic/brood-fleets.png", "columns": 3,
		"factions": [Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.MOSS, Faction.MOSS, Faction.MOSS],
		"items": [
			["钳锋侦察艇", Motion.GLIDE, Rect2i(56, 70, 406, 390), Color("ffb76b")],
			["琥珀护卫舰", Motion.SHIELD, Rect2i(521, 100, 468, 344), Color("ffb76b")],
			["绯巢母舰", Motion.BEACON, Rect2i(1024, 78, 460, 372), Color("ffb76b")],
			["引脉侦察艇", Motion.GLIDE, Rect2i(52, 562, 394, 382), Color("a8efbf")],
			["分枝巡护舰", Motion.GLIDE, Rect2i(515, 581, 509, 327), Color("a8efbf")],
			["绿络指挥舰", Motion.BEACON, Rect2i(1024, 545, 485, 418), Color("a8efbf")],
		],
	},
	"brood_buildings": {
		"title": "巢城设施", "atlas_path": "res://assets/broods/organic/brood-structures.png", "columns": 4,
		"factions": [Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.MOSS, Faction.MOSS, Faction.MOSS, Faction.MOSS],
		"items": [
			["绯卵培育巢", Motion.BREATH, Rect2i(8, 42, 426, 338), Color("ffb76b")],
			["双钳巢门", Motion.BREATH, Rect2i(440, 19, 448, 359), Color("ffb76b")],
			["珀脂腺室", Motion.SPORES, Rect2i(894, 33, 450, 350), Color("ffb76b")],
			["琥珀护巢哨", Motion.BEACON, Rect2i(1354, 4, 410, 377), Color("ffb76b")],
			["三枝感应塔", Motion.BEACON, Rect2i(7, 421, 418, 441), Color("a8efbf")],
			["分脉巢门", Motion.BREATH, Rect2i(433, 455, 456, 384), Color("a8efbf")],
			["叶壳储室", Motion.BREATH, Rect2i(894, 486, 437, 355), Color("a8efbf")],
			["引脉托台", Motion.SPORES, Rect2i(1345, 440, 421, 423), Color("a8efbf")],
		],
	},
	"brood_materials": {
		"title": "虫族材料", "atlas_path": "res://assets/broods/organic/brood-supplies.png", "columns": 4,
		"factions": [Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.MOSS, Faction.MOSS, Faction.MOSS, Faction.MOSS],
		"items": [
			["赤壳片", Motion.STONE, Rect2i(17, 16, 282, 277), Color("ffb76b")],
			["珀脂晶", Motion.VEIN, Rect2i(331, 10, 270, 284), Color("ffb76b")],
			["巢脂块", Motion.STONE, Rect2i(644, 13, 282, 281), Color("ffb76b")],
			["熔核壳", Motion.CRYSTAL, Rect2i(959, 17, 278, 276), Color("ffb76b")],
			["青脉纤维", Motion.STONE, Rect2i(17, 648, 279, 256), Color("a8efbf")],
			["雾脉凝晶", Motion.VEIN, Rect2i(329, 631, 262, 272), Color("a8efbf")],
			["绿络石", Motion.STONE, Rect2i(630, 651, 294, 249), Color("a8efbf")],
			["苔晶核", Motion.CRYSTAL, Rect2i(960, 642, 274, 264), Color("a8efbf")],
		],
	},
	"brood_gear": {
		"title": "虫族道具", "atlas_path": "res://assets/broods/organic/brood-supplies.png", "columns": 4,
		"factions": [Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.MOSS, Faction.MOSS, Faction.MOSS, Faction.MOSS],
		"items": [
			["护壳膏", Motion.BUBBLES, Rect2i(33, 324, 253, 286), Color("ffb76b")],
			["琥珀信标", Motion.BEACON, Rect2i(340, 320, 247, 284), Color("ffb76b")],
			["钳壳扣", Motion.BREATH, Rect2i(627, 332, 292, 263), Color("ffb76b")],
			["绯巢蜕芽", Motion.BREATH, Rect2i(972, 324, 250, 284), Color("ffb76b")],
			["雾帷囊", Motion.SPORES, Rect2i(35, 942, 229, 287), Color("a8efbf")],
			["引脉信标", Motion.BEACON, Rect2i(346, 944, 217, 289), Color("a8efbf")],
			["支巢卷须", Motion.TETHER, Rect2i(635, 956, 271, 280), Color("a8efbf"), Vector2(0.83, 0.78)],
			["绿络蜕种", Motion.BREATH, Rect2i(964, 942, 264, 294), Color("a8efbf")],
		],
	},
	"brood_planets": {
		"title": "虫族星球", "atlas_path": "res://assets/broods/organic/brood-planets.png", "columns": 2,
		"factions": [Faction.CRIMSON, Faction.CRIMSON, Faction.MOSS, Faction.MOSS],
		"items": [
			["赤巢星", Motion.PLANET, Rect2i(57, 59, 502, 510), Color("ffb76b")],
			["珀环星", Motion.PLANET, Rect2i(647, 108, 574, 409), Color("ffb76b")],
			["绿络星", Motion.PLANET, Rect2i(57, 683, 508, 502), Color("a8efbf")],
			["雾脉星", Motion.PLANET, Rect2i(649, 684, 550, 493), Color("a8efbf")],
		],
	},
	"brood_effects": {
		"title": "虫族战斗特效", "atlas_path": "res://assets/broods/organic/brood-effects.png", "columns": 4,
		"factions": [Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.CRIMSON, Faction.MOSS, Faction.MOSS, Faction.MOSS, Faction.MOSS],
		"items": [
			["赤钳弧斩", Motion.GLIDE, Rect2i(18, 100, 412, 289), Color("ffb76b")],
			["琥珀挡盾", Motion.SHIELD, Rect2i(455, 87, 418, 310), Color("ffb76b")],
			["巢垒冲击", Motion.BEACON, Rect2i(902, 200, 411, 154), Color("ffb76b")],
			["回生闭壳", Motion.BREATH, Rect2i(1342, 61, 420, 358), Color("ffb76b")],
			["三叉探波", Motion.BEACON, Rect2i(18, 530, 408, 286), Color("a8efbf")],
			["叶阵干扰", Motion.SPORES, Rect2i(464, 519, 393, 287), Color("a8efbf")],
			["引脉回环", Motion.SPORES, Rect2i(902, 641, 404, 151), Color("a8efbf")],
			["苔脉残影", Motion.GLIDE, Rect2i(1343, 504, 412, 301), Color("a8efbf")],
		],
	},
}

const MOTION_LABELS := {
	Motion.STONE: "矿面掠光",
	Motion.VEIN: "矿脉导能",
	Motion.CRYSTAL: "晶体共鸣",
	Motion.WARP: "悬浮与折跃轨迹",
	Motion.BUBBLES: "液面脉冲与上升气泡",
	Motion.FAN: "滤芯旋转指示",
	Motion.PURIFY: "净化范围扩散",
	Motion.GAUGE: "压力表摆动",
	Motion.SPRAY: "消污喷流",
	Motion.STATUS: "指示灯充能",
	Motion.SCAN: "识别光带扫描",
	Motion.TOOL: "工具闪火",
	Motion.THRUST: "推进器喷流",
	Motion.SHIELD: "护盾展开",
	Motion.BEACON: "信标与回波",
	Motion.TETHER: "牵引回收",
	Motion.CORE: "进化核心充能",
	Motion.RADAR: "扇区探测",
	Motion.PLANET: "地表明暗与卫星过境",
	Motion.STILL: "静态徽记",
	Motion.MECH_EVOLUTION: "初型、改装、终阶三段进化",
	Motion.MECH_ACTION: "待机、移动与专属技能",
	Motion.MECH_IDLE: "待机灯效",
	Motion.BREATH: "呼吸与体表脉光",
	Motion.GLIDE: "掠飞与转向",
	Motion.SPORES: "孢光扩散",
}


static func item_faction(collection: String, index: int) -> int:
	var factions: Array = COLLECTIONS[collection].get("factions", [])
	return Faction.COMMON if factions.is_empty() else int(factions[index])


static func item_source(collection: String, index: int) -> String:
	var pack: Dictionary = COLLECTIONS[collection]
	if pack.has("atlas_path"):
		return pack.atlas_path
	return ATLAS_DIR + pack.atlas + ".png" if pack.has("atlas") else str(pack.items[index][4])
