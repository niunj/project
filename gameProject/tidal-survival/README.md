# 潮汐遗迹

新游戏的第一关原型。以确认的潮汐遗迹画面作为场景底图，在石桥、水闸栈道、楼梯和高台上铺设可走区域，再叠加像素角色、昼夜光色及攻击预警。镜头在画面内小幅跟随玩家。石桥上的营灯可用于强化，沿楼梯上高台可以挑战首领。

## 关卡流程

1. 白天持续 64 秒。采集晶石获得材料，击败潮壳蟹和雾鳍获得金币与材料。
2. 夜晚持续 30 秒。小怪获得更高的生命、速度和伤害，新增的敌群会主动追击玩家。潮壳蟹沿橙色直线冲锋，雾鳍拉开距离后会沿紫色扇面发射弹幕，入夜后改为三发。活到黎明后恢复部分生命，资源重新生成。
3. 白天可在营灯处消耗金币和材料强化攻击或护甲。撑过一个夜晚并完成两次强化后，白天可前往北侧祭坛挑战潮闸守卫。
4. 首领交替释放落点砸击与环形攻势。闪避后可贴近反击，击败守卫即通过本关。

## 操作

- `WASD` 或方向键移动。连按或按住鼠标左键朝指针方向打出三段连击，`J` 朝当前朝向连击。第三段范围更大，可打断小怪蓄力。
- `Space` 或 `Shift` 随当前移动方向闪避，可中断正在进行的出招。`E` 采集晶石。
- 白天在营灯附近按 `1` 强化攻击、按 `2` 强化护甲。
- 白天在祭坛附近按 `R` 发起首领战，`P` 暂停。

## 运行

使用 Godot 4.7.2 打开 `project.godot`，导入完成后按 F5。使用匹配的 Godot 导出模板可运行本机 Web 版。

```sh
mkdir -p build/web
godot --headless --editor --import
godot --headless --export-release Web build/web/index.html
python3 -m http.server 8796 --bind 127.0.0.1 --directory build/web
```

中文界面使用随工程附带的 Noto Sans CJK SC。字体授权随文件保存在 `assets/FONT-OFL.txt`。

## 场景底图

`assets/tidal-ruins.png` 来自确认的第一张样图。用内置图像编辑生成空场景后，按石桥、楼梯和高台的位置绘制通行区域。

```text
Use case: precise-object-edit
Input image: canonical approved game environment art, used as a camera-locked in-game environmental plate.
Remove only the single small pixel-art explorer standing in the center of the foreground stone bridge and remove his small cast shadow to the left. Inpaint the tiny resulting area with the adjacent light beige stone pavers in the same size, direction, colors, grout, texture and sunlight. All other parts of the original image must be carried through as exactly as possible. Registration is essential: the image is a fixed reference for a video game collision map. Preserve exact 16:9 canvas, all architecture, tide gate with turquoise decorations, bridge edges, every visible path, position of stairs and walls, orientation, camera, crop, water, texture, colors and lighting. No zoom, crop, reframing, relighting, repaint of other areas, new objects, people, text or UI. Output a single full-sized clean background.
```

## 主角贴图

`assets/explorer-sprite.png` 使用内置图像生成工具，参考第一张样图中的角色服装。运行时将角色归一到 72 像素高，以最近邻采样呈现。

```text
Use case: stylized-concept
Asset type: one transparent, full-body game character sprite for the existing original HD-2D top-down tidal-exploration prototype. Input image: character costume and palette reference only. Isolate and redraw just the lone ochre-coated explorer from that image, now as a highly legible, professionally crafted higher-detail gameplay sprite.
View and pose: use the three-quarter front view of the reference's small sprite, facing slightly to screen-right, both boot soles visible at the same ground baseline, natural standing exploration pose, simple compact silhouette. The player is an adult explorer, head roughly one quarter of total height. Wide brown olive felt hat with tan band, warm tan skin with readable eyes and nose, weathered ochre field coat and muted jade neck scarf, richly shaded small dark leather backpack, deep brown trousers and walking boots. Individual folds, seams and leather trim must read at in-game scale.
Art: true high-quality sprite pixel art with the density of a character drawn on a 48 by 64 logical pixel grid and presented upscaled with perfectly crisp large pixels. Coherent dark brown edges using selective outlines, controlled palette and restrained directional leather/cloth highlights, compact color clusters rather than pixel noise. Detailed and polished without being painterly. Contemporary high-quality pixel RPG production sprite, fully original. The style must pair well with the softly lit detailed 3D stone and water in the reference.
Output: single centered sprite filling the transparent canvas vertically, with ample alpha-clear margins at the hat and boots, genuine full transparency around the complete silhouette and between any open limbs. No scene, ground, contact shadow, background color or checkerboard, decorative border, text, weapons, additional objects, poses or characters.
```
