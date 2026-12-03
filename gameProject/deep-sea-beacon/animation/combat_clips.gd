extends RefCounted
## Timeline coordinates use the preview stage's 912 × 312 logical canvas.
## Actor rows store art, display height, keys [seconds, x, foot y, pose], and optional tint/show interval.
## Effect rows store kind, start, duration, color, two stage anchors, and extent.

const GROUPS := {
	"徒步": ["foot_lu", "foot_he", "foot_cen"],
	"机甲基础": ["frost_basic", "rampart_basic", "whale_basic"],
	"机甲技能": ["frost", "rampart", "whale"],
	"飞船": ["scout", "escort", "capital"],
	"舰队": ["azure_fleet", "foundry_fleet", "crown_fleet"],
	"终战": ["boss_trace", "boss_guard", "boss_break"],
}

const CLIPS := {
	"frost_basic": {
		"title": "霜隼 · 侧移与普通射击", "note": "交替移动帧压低重心，滑到侧面后打出一次青色普攻。", "duration": 3.00,
		"phases": [[0.15, "待机"], [0.47, "滑步"], [1.40, "普通射击"], [2.20, "收招"]],
		"actors": [
			["frost", 170.0, [[0.00, Vector2(226, 238), 0], [0.48, Vector2(226, 238), 1], [0.67, Vector2(257, 228), 2], [0.86, Vector2(286, 222), 1], [1.03, Vector2(310, 222), 2], [1.40, Vector2(337, 220), 3], [1.58, Vector2(323, 221), 3], [2.21, Vector2(326, 221), 0]]],
			["guard", 142.0, [[0.00, Vector2(653, 225), 0], [1.78, Vector2(660, 225), 0], [1.96, Vector2(681, 224), 0]]],
		],
		"effects": [
			["trail", 0.49, 0.59, Color("70ddef"), Vector2(220, 223), Vector2(311, 214), 39.0],
			["bolt", 1.42, 0.34, Color("8bf9ff"), Vector2(414, 159), Vector2(651, 167), 15.0],
			["impact", 1.76, 0.55, Color("c5faff"), Vector2(647, 168), Vector2(729, 151), 45.0],
		],
	},
	"rampart_basic": {
		"title": "玄垒 · 重踏与受击恢复", "note": "重踏前移，受击向后沉身，再抬臂完成一次普通攻击。", "duration": 3.24,
		"phases": [[0.15, "待机"], [0.51, "重踏"], [1.23, "承击"], [2.06, "还击"]],
		"actors": [
			["rampart", 180.0, [[0.00, Vector2(294, 236), 0], [0.52, Vector2(294, 237), 1], [0.74, Vector2(315, 239), 2], [1.01, Vector2(340, 239), 1], [1.29, Vector2(326, 244), 4], [1.86, Vector2(330, 241), 2], [2.07, Vector2(351, 235), 3], [2.53, Vector2(349, 239), 0]]],
			["drone", 89.0, [[0.00, Vector2(688, 209), 0], [2.57, Vector2(688, 209), 0], [2.74, Vector2(713, 209), 0]]],
		],
		"effects": [
			["wave", 0.71, 0.39, Color("a38970"), Vector2(312, 244), Vector2(312, 244), 36.0],
			["line_warn", 0.63, 0.39, Color("f39658"), Vector2(682, 165), Vector2(340, 177), 21.0],
			["bolt", 1.04, 0.25, Color("fa8d68"), Vector2(682, 163), Vector2(346, 172), 15.0],
			["impact", 1.27, 0.61, Color("ffd08c"), Vector2(352, 176), Vector2(293, 153), 45.0],
			["bolt", 2.10, 0.41, Color("f8c889"), Vector2(435, 172), Vector2(677, 172), 19.0],
			["impact", 2.50, 0.49, Color("ffdcb2"), Vector2(687, 171), Vector2(738, 163), 39.0],
		],
	},
	"whale_basic": {
		"title": "弧鲸 · 悬移与短点放", "note": "悬浮侧移后回正，两发短脉冲各有独立尾迹和命中。", "duration": 3.14,
		"phases": [[0.13, "悬浮"], [0.58, "侧移"], [1.36, "短点放"], [2.32, "复位"]],
		"actors": [
			["whale", 154.0, [[0.00, Vector2(242, 223), 0], [0.58, Vector2(238, 218), 1], [0.86, Vector2(268, 187), 2], [1.10, Vector2(315, 175), 1], [1.39, Vector2(331, 179), 3], [1.79, Vector2(333, 184), 3], [2.32, Vector2(331, 190), 0]]],
			["drone", 72.0, [[0.00, Vector2(666, 203), 0], [1.77, Vector2(670, 201), 0], [2.12, Vector2(694, 201), 0]]],
		],
		"effects": [
			["trail", 0.61, 0.55, Color("a487f1"), Vector2(227, 208), Vector2(325, 155), 39.0],
			["bolt", 1.39, 0.34, Color("aeb0ff"), Vector2(402, 139), Vector2(662, 172), 14.0],
			["bolt", 1.76, 0.34, Color("dca8f7"), Vector2(408, 155), Vector2(674, 172), 15.0],
			["impact", 1.73, 0.46, Color("c8b0ff"), Vector2(663, 171), Vector2(727, 159), 33.0],
			["impact", 2.09, 0.48, Color("ead3fd"), Vector2(677, 172), Vector2(746, 159), 36.0],
		],
	},
	"foot_lu": {
		"title": "陆衡 · 侧滑射击", "note": "横向撤离窄条预警，转身发射青色脉冲。", "duration": 2.80,
		"phases": [[0.12, "准备"], [0.62, "侧滑"], [1.32, "回身射击"], [2.05, "收招"]],
		"actors": [
			["lu", 123.0, [[0.00, Vector2(185, 220), 0], [0.55, Vector2(185, 220), 0], [0.61, Vector2(194, 215), 2], [1.10, Vector2(286, 245), 2], [1.30, Vector2(295, 244), 1], [1.71, Vector2(285, 244), 1], [2.02, Vector2(282, 244), 3], [2.42, Vector2(286, 244), 0]]],
			["drone", 69.0, [[0.00, Vector2(695, 193), 0], [1.65, Vector2(694, 193), 0], [1.73, Vector2(708, 197), 0], [2.22, Vector2(701, 195), 0]]],
		],
		"effects": [
			["line_warn", 0.18, 0.52, Color("f79b54"), Vector2(681, 176), Vector2(162, 176), 21.0],
			["trail", 0.61, 0.46, Color("8ce8ff"), Vector2(184, 209), Vector2(283, 229), 42.0],
			["bolt", 0.68, 0.24, Color("ff936a"), Vector2(682, 176), Vector2(156, 176), 14.0],
			["bolt", 1.31, 0.33, Color("83f3ff"), Vector2(338, 196), Vector2(691, 165), 17.0],
			["impact", 1.64, 0.54, Color("bbf7ff"), Vector2(694, 167), Vector2(760, 157), 38.0],
		],
	},
	"foot_he": {
		"title": "贺砺 · 举盾推进", "note": "举盾承接来袭，短步推进并用盾面推出冲击。", "duration": 2.80,
		"phases": [[0.14, "接敌"], [0.53, "举盾"], [1.23, "推盾"], [2.00, "收招"]],
		"actors": [
			["he", 127.0, [[0.00, Vector2(341, 224), 0], [0.50, Vector2(341, 224), 0], [0.52, Vector2(338, 225), 1], [0.91, Vector2(330, 225), 1], [1.21, Vector2(366, 225), 1], [1.28, Vector2(405, 226), 2], [1.63, Vector2(456, 229), 2], [1.94, Vector2(446, 229), 3], [2.51, Vector2(447, 229), 0]]],
			["drone", 76.0, [[0.00, Vector2(602, 225), 0], [1.50, Vector2(602, 225), 0], [1.61, Vector2(630, 225), 0], [2.00, Vector2(655, 229), 0]]],
		],
		"effects": [
			["line_warn", 0.16, 0.53, Color("ef9d56"), Vector2(593, 187), Vector2(357, 188), 23.0],
			["shield", 0.52, 0.81, Color("ffd37e"), Vector2(353, 199), Vector2(608, 196), 62.0],
			["bolt", 0.67, 0.20, Color("ff8c72"), Vector2(594, 184), Vector2(401, 185), 20.0],
			["impact", 0.86, 0.46, Color("fff1b6"), Vector2(403, 185), Vector2(428, 148), 33.0],
			["wave", 1.35, 0.52, Color("ffbc69"), Vector2(469, 221), Vector2(627, 221), 75.0],
			["impact", 1.58, 0.50, Color("ffce8b"), Vector2(597, 192), Vector2(657, 190), 39.0],
		],
	},
	"foot_cen": {
		"title": "岑遥 · 无人机掩护", "note": "手势放出无人机，在恢复终端期间拦截来袭。", "duration": 3.20,
		"phases": [[0.14, "抬手"], [0.62, "部署"], [1.44, "拦截"], [2.28, "复位"]],
		"actors": [
			["cen", 126.0, [[0.00, Vector2(214, 224), 0], [0.25, Vector2(214, 224), 1], [0.66, Vector2(221, 225), 2], [1.85, Vector2(221, 225), 2], [2.22, Vector2(212, 225), 3], [2.83, Vector2(214, 224), 0]]],
			["terminal", 108.0, [[0.00, Vector2(344, 222), 0]]],
			["drone", 79.0, [[0.00, Vector2(698, 198), 0], [2.20, Vector2(706, 196), 0]]],
		],
		"effects": [
			["drone", 0.61, 1.62, Color("bcabff"), Vector2(260, 174), Vector2(456, 136), 25.0],
			["link", 0.95, 1.28, Color("b38cfa"), Vector2(251, 173), Vector2(345, 175), 12.0],
			["line_warn", 0.88, 0.58, Color("f49b63"), Vector2(687, 170), Vector2(251, 172), 23.0],
			["bolt", 1.45, 0.23, Color("ff9775"), Vector2(689, 169), Vector2(464, 169), 16.0],
			["shield", 1.49, 0.62, Color("b6a9ff"), Vector2(454, 167), Vector2(700, 170), 55.0],
			["impact", 1.68, 0.52, Color("f4ddff"), Vector2(499, 169), Vector2(545, 140), 43.0],
		],
	},
	"frost": {
		"title": "霜隼 · 折线突刺", "note": "两段换向，冰青尾焰标记轨迹，月牙命中后制动。", "duration": 3.20,
		"phases": [[0.15, "预备"], [0.65, "第一段"], [1.14, "换向斩击"], [1.90, "制动"]],
		"actors": [
			["frost", 170.0, [[0.00, Vector2(173, 239), 0], [0.50, Vector2(173, 239), 4], [0.68, Vector2(236, 240), 5], [1.03, Vector2(412, 166), 5], [1.19, Vector2(471, 195), 6], [1.49, Vector2(551, 228), 6], [1.90, Vector2(531, 229), 7], [2.62, Vector2(528, 230), 0]]],
			["guard", 145.0, [[0.00, Vector2(650, 221), 0], [1.47, Vector2(650, 221), 0], [1.57, Vector2(677, 227), 0], [2.15, Vector2(671, 227), 0]]],
		],
		"effects": [
			["fan_warn", 0.16, 0.62, Color("ff9c61"), Vector2(648, 210), Vector2(251, 219), 327.0],
			["trail", 0.67, 0.47, Color("5eeaff"), Vector2(165, 224), Vector2(420, 152), 61.0],
			["trail", 1.13, 0.49, Color("92f7ff"), Vector2(405, 150), Vector2(553, 204), 49.0],
			["slash", 1.22, 0.47, Color("89f8ff"), Vector2(572, 174), Vector2(671, 190), 104.0],
			["impact", 1.49, 0.63, Color("d5feff"), Vector2(635, 169), Vector2(734, 155), 62.0],
			["wave", 1.81, 0.68, Color("7aebff"), Vector2(526, 228), Vector2(526, 228), 55.0],
		],
	},
	"rampart": {
		"title": "玄垒 · 壁垒反击", "note": "铜金护盾先承击，再释放扇形盾波并给友军补盾。", "duration": 3.36,
		"phases": [[0.15, "来袭预警"], [0.70, "精准格挡"], [1.32, "扇形反击"], [2.24, "补盾复位"]],
		"actors": [
			["rampart", 180.0, [[0.00, Vector2(306, 237), 0], [0.49, Vector2(306, 237), 4], [0.85, Vector2(295, 240), 5], [1.14, Vector2(306, 237), 5], [1.36, Vector2(365, 229), 6], [1.75, Vector2(412, 224), 6], [2.17, Vector2(403, 228), 7], [2.82, Vector2(386, 231), 0]]],
			["guard", 145.0, [[0.00, Vector2(672, 219), 0], [1.81, Vector2(669, 223), 0], [2.02, Vector2(714, 224), 0]]],
			["drone", 64.0, [[0.00, Vector2(172, 235), 0]]],
		],
		"effects": [
			["line_warn", 0.16, 0.54, Color("ffa46b"), Vector2(660, 161), Vector2(304, 171), 25.0],
			["shield", 0.60, 0.84, Color("ffc369"), Vector2(341, 166), Vector2(696, 166), 91.0],
			["bolt", 0.73, 0.30, Color("ff9264"), Vector2(656, 163), Vector2(407, 169), 26.0],
			["impact", 1.03, 0.58, Color("fff1b7"), Vector2(405, 171), Vector2(466, 135), 57.0],
			["fan", 1.40, 0.63, Color("ffba65"), Vector2(402, 203), Vector2(694, 202), 257.0],
			["impact", 1.88, 0.58, Color("ffdc9c"), Vector2(666, 167), Vector2(744, 149), 51.0],
			["shield", 2.15, 0.72, Color("f7d28a"), Vector2(186, 204), Vector2(570, 199), 48.0],
		],
	},
	"whale": {
		"title": "弧鲸 · 双脉冲阵列", "note": "第一圈扫出弱点，第二圈扩成紫色区域干扰。", "duration": 3.50,
		"phases": [[0.12, "蓄能"], [0.68, "首波扫描"], [1.58, "二波干扰"], [2.75, "衰减"]],
		"actors": [
			["whale", 158.0, [[0.00, Vector2(223, 231), 0], [0.43, Vector2(247, 221), 4], [0.71, Vector2(264, 218), 5], [1.35, Vector2(275, 215), 5], [1.61, Vector2(294, 211), 6], [2.21, Vector2(285, 221), 7], [2.84, Vector2(279, 225), 0]]],
			["drone", 69.0, [[0.00, Vector2(683, 176), 0], [1.81, Vector2(683, 176), 0], [2.04, Vector2(712, 161), 0]]],
			["guard", 137.0, [[0.00, Vector2(617, 236), 0], [1.94, Vector2(617, 236), 0], [2.17, Vector2(634, 240), 0]]],
		],
		"effects": [
			["wave", 0.42, 0.51, Color("b9a5ff"), Vector2(239, 156), Vector2(239, 156), 58.0],
			["bolt", 0.70, 0.30, Color("cbb3fa"), Vector2(310, 157), Vector2(613, 169), 21.0],
			["wave", 0.99, 0.58, Color("d2c7ff"), Vector2(613, 186), Vector2(613, 186), 110.0],
			["lock", 1.17, 0.82, Color("c9b1ff"), Vector2(625, 157), Vector2(625, 157), 45.0],
			["wave", 1.60, 1.10, Color("a77dff"), Vector2(614, 188), Vector2(614, 188), 179.0],
			["field", 1.72, 1.18, Color("9879ff"), Vector2(614, 188), Vector2(614, 188), 156.0],
			["impact", 1.91, 0.58, Color("e2c3ff"), Vector2(643, 158), Vector2(710, 162), 50.0],
		],
	},
	"scout": {
		"title": "侦察艇 · 加速扫描", "note": "先加速绕开预警，再用扇形探波标出目标。", "duration": 3.30, "space": true,
		"phases": [[0.14, "来袭"], [0.60, "加速"], [1.40, "扫描"], [2.42, "目标标出"]],
		"actors": [
			["scout", 110.0, [[0.00, Vector2(174, 212), 0], [0.50, Vector2(192, 216), 0], [0.75, Vector2(302, 224), 0], [1.17, Vector2(479, 117), 0], [1.53, Vector2(514, 103), 0], [2.12, Vector2(540, 103), 0], [2.86, Vector2(567, 108), 0]]],
			["hostile", 115.0, [[0.00, Vector2(755, 208), 0], [1.56, Vector2(760, 213), 0], [2.70, Vector2(753, 213), 0]]],
		],
		"effects": [
			["line_warn", 0.17, 0.64, Color("ee9360"), Vector2(734, 167), Vector2(147, 205), 26.0],
			["trail", 0.60, 0.62, Color("67e8ff"), Vector2(166, 208), Vector2(454, 113), 51.0],
			["bolt", 0.80, 0.37, Color("ff886e"), Vector2(733, 170), Vector2(153, 209), 22.0],
			["fan", 1.34, 0.82, Color("79f5e9"), Vector2(508, 70), Vector2(767, 178), 282.0],
			["lock", 2.11, 0.95, Color("a0fff3"), Vector2(753, 159), Vector2(753, 159), 58.0],
		],
	},
	"escort": {
		"title": "护卫舰 · 侧翼截击", "note": "护卫舰入位展开青盾，拦下射向运输船的弹流。", "duration": 3.30, "space": true,
		"phases": [[0.12, "跟航"], [0.71, "切入"], [1.38, "拦截"], [2.48, "护送脱离"]],
		"actors": [
			["escort", 134.0, [[0.00, Vector2(234, 230), 0], [0.61, Vector2(271, 213), 0], [0.94, Vector2(402, 165), 0], [1.52, Vector2(436, 167), 0], [2.34, Vector2(464, 173), 0], [2.90, Vector2(523, 155), 0]]],
			["transport", 140.0, [[0.00, Vector2(276, 127), 0], [1.28, Vector2(289, 119), 0], [2.91, Vector2(357, 103), 0]]],
			["hostile", 101.0, [[0.00, Vector2(778, 221), 0], [3.10, Vector2(754, 222), 0]]],
		],
		"effects": [
			["line_warn", 0.30, 0.65, Color("e6a07e"), Vector2(763, 182), Vector2(302, 91), 27.0],
			["trail", 0.66, 0.52, Color("8cecff"), Vector2(239, 202), Vector2(407, 138), 43.0],
			["shield", 1.03, 1.45, Color("7aeecd"), Vector2(449, 147), Vector2(768, 175), 105.0],
			["bolt", 1.15, 0.33, Color("ff9472"), Vector2(760, 175), Vector2(535, 154), 24.0],
			["impact", 1.48, 0.50, Color("d5fff0"), Vector2(534, 152), Vector2(588, 121), 54.0],
			["bolt", 1.62, 0.32, Color("ffa085"), Vector2(758, 182), Vector2(530, 174), 15.0],
			["impact", 1.94, 0.54, Color("befbe6"), Vector2(538, 173), Vector2(578, 189), 46.0],
		],
	},
	"capital": {
		"title": "旗舰 · 标定后齐射", "note": "先校准远方弱点，舰艏蓄能后打一轮金色齐射。", "duration": 3.50, "space": true,
		"phases": [[0.20, "目标标定"], [0.85, "蓄能"], [1.52, "齐射"], [2.33, "余波"]],
		"actors": [
			["capital", 196.0, [[0.00, Vector2(267, 236), 0], [1.45, Vector2(275, 228), 0], [1.57, Vector2(256, 230), 0], [1.91, Vector2(267, 229), 0], [2.85, Vector2(269, 228), 0]]],
			["hostile", 137.0, [[0.00, Vector2(762, 173), 0], [1.81, Vector2(760, 174), 0], [2.04, Vector2(793, 172), 0], [2.96, Vector2(803, 174), 0]]],
		],
		"effects": [
			["lock", 0.19, 1.37, Color("ffda82"), Vector2(732, 138), Vector2(732, 138), 55.0],
			["wave", 0.70, 0.81, Color("ffd17b"), Vector2(349, 145), Vector2(349, 145), 73.0],
			["beam", 1.52, 0.43, Color("ffe29b"), Vector2(357, 135), Vector2(732, 137), 34.0],
			["beam", 1.62, 0.29, Color("ffa85c"), Vector2(341, 159), Vector2(730, 147), 14.0],
			["impact", 1.83, 0.79, Color("fff5ca"), Vector2(736, 142), Vector2(804, 111), 88.0],
			["wave", 1.99, 0.81, Color("ffd68b"), Vector2(745, 143), Vector2(745, 143), 100.0],
		],
	},
	"azure_fleet": {
		"title": "苍穹舰队 · 探测与轮换", "note": "先遣艇交替前出，扫出真目标，后排编队接力。", "duration": 3.50, "space": true,
		"phases": [[0.16, "展开"], [0.68, "交替前出"], [1.39, "联线探测"], [2.47, "锁定"]],
		"actors": [
			["scout", 73.0, [[0.00, Vector2(168, 202), 0], [0.72, Vector2(262, 184), 0], [1.42, Vector2(494, 116), 0], [2.80, Vector2(580, 109), 0]]],
			["scout", 73.0, [[0.00, Vector2(134, 139), 0], [1.05, Vector2(184, 139), 0], [1.77, Vector2(411, 229), 0], [2.80, Vector2(511, 239), 0]]],
			["escort", 112.0, [[0.00, Vector2(209, 250), 0], [1.06, Vector2(241, 245), 0], [2.55, Vector2(349, 208), 0]]],
			["hostile", 112.0, [[0.00, Vector2(769, 191), 0]]],
		],
		"effects": [
			["trail", 0.68, 0.59, Color("85eafe"), Vector2(164, 171), Vector2(492, 93), 44.0],
			["trail", 1.17, 0.60, Color("75d5ff"), Vector2(194, 120), Vector2(416, 208), 43.0],
			["link", 1.58, 1.25, Color("70ecf1"), Vector2(491, 95), Vector2(448, 220), 14.0],
			["fan", 1.73, 0.77, Color("89f6ff"), Vector2(525, 95), Vector2(767, 152), 257.0],
			["lock", 2.29, 0.99, Color("acf8fa"), Vector2(761, 147), Vector2(761, 147), 56.0],
			["bolt", 2.49, 0.43, Color("a9f2ff"), Vector2(388, 184), Vector2(758, 149), 13.0],
			["impact", 2.90, 0.50, Color("d9fbff"), Vector2(754, 149), Vector2(813, 141), 43.0],
		],
	},
	"foundry_fleet": {
		"title": "铸环舰队 · 联装盾阵", "note": "两艘护卫舰连盾，中央运输艇沿保护区穿行。", "duration": 3.60, "space": true,
		"phases": [[0.13, "编队就位"], [0.75, "联装上线"], [1.49, "承压"], [2.58, "运载脱离"]],
		"actors": [
			["foundry", 117.0, [[0.00, Vector2(251, 133), 0], [0.68, Vector2(330, 97), 0], [1.40, Vector2(412, 103), 0], [3.12, Vector2(484, 108), 0]]],
			["foundry", 117.0, [[0.00, Vector2(249, 247), 0], [0.68, Vector2(333, 238), 0], [1.40, Vector2(415, 224), 0], [3.12, Vector2(483, 228), 0]]],
			["transport", 103.0, [[0.00, Vector2(171, 191), 0], [1.30, Vector2(208, 177), 0], [2.32, Vector2(285, 174), 0], [3.13, Vector2(395, 168), 0]]],
			["hostile", 116.0, [[0.00, Vector2(785, 212), 0]]],
		],
		"effects": [
			["link", 0.85, 2.22, Color("ffc479"), Vector2(389, 67), Vector2(449, 190), 17.0],
			["shield", 1.04, 2.19, Color("eab46e"), Vector2(438, 139), Vector2(781, 145), 122.0],
			["bolt", 1.31, 0.36, Color("ff8c71"), Vector2(761, 145), Vector2(529, 126), 20.0],
			["impact", 1.66, 0.50, Color("fff2a8"), Vector2(534, 125), Vector2(561, 104), 48.0],
			["bolt", 1.93, 0.35, Color("ff8c71"), Vector2(767, 164), Vector2(547, 178), 19.0],
			["impact", 2.27, 0.55, Color("ffe7a0"), Vector2(545, 175), Vector2(578, 182), 51.0],
			["wave", 2.56, 0.70, Color("f1bf85"), Vector2(446, 145), Vector2(446, 145), 127.0],
		],
	},
	"crown_fleet": {
		"title": "曜冠舰队 · 校时集火", "note": "三组阵位先同步时钟，主炮在同一标记上合击。", "duration": 3.70, "space": true,
		"phases": [[0.20, "分散站位"], [0.88, "跨域校时"], [1.72, "三点齐射"], [2.66, "解除同步"]],
		"actors": [
			["capital", 162.0, [[0.00, Vector2(211, 223), 0], [0.86, Vector2(264, 213), 0], [1.80, Vector2(251, 214), 0], [3.20, Vector2(280, 210), 0]]],
			["crown_escort", 104.0, [[0.00, Vector2(253, 110), 0], [0.80, Vector2(369, 106), 0], [1.84, Vector2(354, 108), 0], [3.18, Vector2(387, 106), 0]]],
			["crown_escort", 104.0, [[0.00, Vector2(263, 274), 0], [0.80, Vector2(369, 272), 0], [1.84, Vector2(357, 274), 0], [3.18, Vector2(390, 270), 0]]],
			["hostile", 140.0, [[0.00, Vector2(774, 200), 0], [2.12, Vector2(774, 200), 0], [2.27, Vector2(814, 198), 0], [3.28, Vector2(818, 201), 0]]],
		],
		"effects": [
			["link", 0.85, 1.56, Color("efd895"), Vector2(251, 168), Vector2(389, 68), 16.0],
			["link", 0.85, 1.56, Color("efd895"), Vector2(251, 168), Vector2(391, 228), 16.0],
			["lock", 1.05, 1.37, Color("ffeaa1"), Vector2(760, 156), Vector2(760, 156), 58.0],
			["beam", 1.72, 0.47, Color("ffdc88"), Vector2(300, 144), Vector2(755, 153), 21.0],
			["beam", 1.76, 0.36, Color("ffc775"), Vector2(405, 66), Vector2(755, 152), 14.0],
			["beam", 1.80, 0.36, Color("fff3b2"), Vector2(406, 233), Vector2(755, 153), 13.0],
			["impact", 2.13, 0.90, Color("fff3c7"), Vector2(753, 154), Vector2(833, 126), 97.0],
		],
	},
	"boss_trace": {
		"title": "岑启明 · 辨认真身", "note": "回生分出两条假航迹，苍穹记录点亮真身。", "duration": 3.65,
		"phases": [[0.17, "回生"], [0.67, "双假航迹"], [1.68, "航迹校验"], [2.49, "真身标出"]],
		"actors": [
			["boss", 211.0, [[0.00, Vector2(656, 231), 0], [0.63, Vector2(655, 232), 2], [1.34, Vector2(637, 217), 1], [1.61, Vector2(690, 226), 2], [2.45, Vector2(684, 228), 0], [3.40, Vector2(684, 228), 0]]],
			["boss", 165.0, [[0.00, Vector2(544, 138), 2], [0.80, Vector2(553, 136), 1], [1.34, Vector2(487, 145), 1], [1.82, Vector2(459, 146), 2]], Color("a77cff70"), 0.66, 1.92],
			["boss", 165.0, [[0.00, Vector2(682, 282), 2], [0.85, Vector2(654, 279), 1], [1.35, Vector2(614, 265), 1], [1.82, Vector2(572, 259), 2]], Color("af74f269"), 0.73, 1.95],
			["whale", 123.0, [[0.00, Vector2(180, 250), 0], [1.60, Vector2(213, 241), 4], [1.94, Vector2(235, 229), 5], [2.54, Vector2(237, 228), 0]]],
		],
		"effects": [
			["regen", 0.16, 0.59, Color("ef69b2"), Vector2(665, 140), Vector2(665, 140), 79.0],
			["trail", 0.71, 0.65, Color("c97bff"), Vector2(661, 210), Vector2(487, 142), 64.0],
			["trail", 0.80, 0.69, Color("c97bff"), Vector2(658, 210), Vector2(613, 262), 64.0],
			["fan", 1.60, 0.72, Color("a3ebff"), Vector2(260, 175), Vector2(682, 165), 374.0],
			["lock", 2.05, 1.26, Color("99fbff"), Vector2(680, 145), Vector2(680, 145), 86.0],
			["impact", 2.42, 0.63, Color("dbfbff"), Vector2(682, 141), Vector2(748, 120), 47.0],
		],
	},
	"boss_guard": {
		"title": "联装盾阵 · 保住同步点", "note": "Boss 连续干扰，铸环编队压住中心，弧鲸清理同步区域。", "duration": 3.80,
		"phases": [[0.17, "干扰预警"], [0.82, "协防"], [1.47, "承压"], [2.50, "同步点保住"]],
		"actors": [
			["boss", 213.0, [[0.00, Vector2(720, 221), 0], [0.60, Vector2(690, 220), 1], [1.46, Vector2(706, 223), 2], [2.34, Vector2(688, 221), 1], [3.24, Vector2(709, 217), 0]]],
			["whale", 130.0, [[0.00, Vector2(220, 250), 0], [0.95, Vector2(273, 246), 4], [1.96, Vector2(327, 223), 5], [2.28, Vector2(377, 237), 6], [3.28, Vector2(385, 235), 0]]],
			["terminal", 104.0, [[0.00, Vector2(484, 220), 0]]],
		],
		"effects": [
			["circle_warn", 0.18, 0.72, Color("ff9868"), Vector2(493, 196), Vector2(493, 196), 130.0],
			["shield", 0.81, 2.45, Color("f3c976"), Vector2(491, 195), Vector2(708, 183), 131.0],
			["link", 0.90, 2.19, Color("fdd284"), Vector2(392, 104), Vector2(461, 169), 13.0],
			["link", 0.90, 2.19, Color("fdd284"), Vector2(393, 276), Vector2(462, 214), 13.0],
			["beam", 1.18, 0.30, Color("f18db4"), Vector2(662, 125), Vector2(598, 185), 27.0],
			["impact", 1.46, 0.57, Color("ffeeb1"), Vector2(595, 182), Vector2(651, 162), 61.0],
			["wave", 2.08, 0.89, Color("bba3fd"), Vector2(484, 204), Vector2(484, 204), 130.0],
			["beam", 2.28, 0.37, Color("fa8cbd"), Vector2(661, 132), Vector2(605, 174), 20.0],
			["impact", 2.64, 0.45, Color("ffeeb4"), Vector2(600, 174), Vector2(652, 139), 45.0],
		],
	},
	"boss_break": {
		"title": "断轨同步 · 打开核心窗口", "note": "青、金、紫三路信号收束，冻结回生，暴露洋红核心。", "duration": 4.15,
		"phases": [[0.17, "回生蓄势"], [0.88, "三路同步"], [1.90, "核心暴露"], [3.10, "核心击破"]],
		"actors": [
			["boss", 224.0, [[0.00, Vector2(649, 226), 2], [0.84, Vector2(650, 227), 2], [1.49, Vector2(653, 228), 1], [1.93, Vector2(667, 235), 3], [2.96, Vector2(664, 235), 3], [3.21, Vector2(689, 242), 3], [3.91, Vector2(689, 240), 3]]],
			["whale", 149.0, [[0.00, Vector2(202, 234), 0], [0.75, Vector2(230, 234), 4], [1.34, Vector2(247, 228), 5], [1.93, Vector2(257, 221), 6], [2.37, Vector2(260, 221), 6], [2.74, Vector2(257, 224), 7], [3.62, Vector2(254, 226), 0]]],
		],
		"effects": [
			["regen", 0.17, 0.94, Color("ea6aa8"), Vector2(648, 143), Vector2(648, 143), 110.0],
			["link", 0.82, 1.67, Color("77e9ff"), Vector2(410, 80), Vector2(649, 143), 19.0],
			["link", 0.88, 1.62, Color("ffd68a"), Vector2(433, 260), Vector2(649, 143), 19.0],
			["link", 0.97, 1.68, Color("c7a4ff"), Vector2(267, 154), Vector2(649, 143), 22.0],
			["sync", 1.30, 1.23, Color("c6adff"), Vector2(652, 152), Vector2(652, 152), 147.0],
			["lock", 1.88, 1.26, Color("efb0f9"), Vector2(654, 148), Vector2(654, 148), 45.0],
			["beam", 2.74, 0.34, Color("d3adff"), Vector2(310, 153), Vector2(651, 147), 28.0],
			["impact", 3.06, 0.84, Color("fff0cf"), Vector2(656, 147), Vector2(761, 121), 97.0],
			["wave", 3.17, 0.84, Color("ff95b9"), Vector2(665, 163), Vector2(665, 163), 163.0],
		],
	},
}
