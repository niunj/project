# 四类实测地形样区

这四处是单独的渲染检查样区。默认工程仍用凯库拉。原始裁片、来源清单、配方和场景位于本地 models/Terrain/Regions 下，按仓库规则不随源码分发。每个地区保留 scene 基础版和 detail 细化版，二者共享原始地形。搬运时保留整个地区目录、共享植被库和工程引用的地球背景。

|目录|范围|航片采集日|标称像元|细化类型|对照机位（从 0 开始）|
|---|---|---|---|---|---|
|baker-ice|1.2 km 见方|2023-09-15|60 cm|alpine|0|
|imperial-dunes|1.4 km 见方|2024-05-25|60 cm|dunes|4|
|sedona-airfield|1.6 km 见方|2023-06-15|30 cm|airfield|0|
|olympic-rocks|760 m 见方|2023-08-13|60 cm|island|0|

## 数据边界

- 原始高程为 USGS 3DEP 1 m DEM，使用 NOAA GEOID18 将正高转换成椭球高。每个 sources/receipt.json 记录地址、范围和裁片校验和。水平基准未进行历元和构造运动修正。贝克山高程来自 2015 年，不能据 2023 年的积雪影像反推当年冰裂隙的真实深度。
- 输入为已配准、按 RGB 和近红外排列的四波段 8 位 NAIP。第四波段标记为 Alpha 的文件会被拒绝。必须先从数据目录确认该波段为 NIR，再校正元数据。近红外差值、亮度、坡度和陆地掩膜共同产生 1 m 显示权重。覆盖面积是权重积分，各层允许重叠。
- terrain_imagery_tiers 中每页的 biome_weights_path 使用线性 RGBA，依次为沙、雪冰、裸岩、绿色植被。四通道按覆盖率平均。该页独占原有材质槽，不能和旧地面材质或边界图混用。地形占用单元保留 5 m，显示权重不修改碰撞或传感器材质。
- 岛屿树种、株高和冠幅为推定，未使用树高点云。水位根据平坦水域估计，未测海底。机场地物基于人工复核的屋顶矩形，连续机库排会做合并，开间、细部和高度为推定。新机库按静态结构参与原有体素链路，0.38 m 是建模参数。移动或重设锚点需重新核对轮廓。

## 复现

在项目根目录执行。Python 环境需要 NumPy、SciPy、Rasterio、pyproj 和 Pillow。以下示例由现有基础版生成一个独立版本，输出目录必须不存在。机场额外传入 --structures 和地区内的 roof-traces.json。若基础版有 scene.topic.json 则同时生成正式程序入口。

```bash
p=models/Terrain/Regions/olympic-rocks
python3 tools/earth/bake_gis_biomes.py "$p/scene" "$p/sources/rgb.tif" island "$p/review"
python3 tools/earth/compare_survey_surfaces.py "$p/scene/roam.json" "$p/review/roam.json" build/island-review --camera 0
build/no-vsg-product/gui/native_earth/vsgraysim_earth --native-roam "$p/review/roam.json"
build/no-vsg-product/app/vsgraysim_scene_designer --scene-topic "$p/review/scene.topic.json"
```

对照工具使用自研原生 Vulkan 视图生成 1600×900 显示帧，拒绝机位、曝光、UTC、范围或锚点不一致的输入。局部诊断没有加载正式视口的全球背景。另用 tests/native_product_views.py 检查暂停状态的三个 Qt 视口，核对对象数、时刻、版本、主控与显控云场摘要以及设计器网格点击。视口尺寸和流送层级可不同，不能由这些断言推导出逐像素一致或持续实时运行。

## 外围接续和程序化接地

四个样区的 horizon 版本共用 TerrainRuntime 和原生视口。下表记录显示边界，内区范围和测量精度仍以上表为准。每个版本的 context-report.json 含来源 URL、色差修正、补洞数和推定植被统计。

|样区|高程与影像过渡总边长|显示处理|
|---|---:|---|
|贝克山|43.2 km|局部冰岩、山脊、远山。10 m 真彩色影像用另一时相补洞，剩下 4 个点取相邻有效像元|
|帝王沙丘|16 km|局部风纹与外围沙丘。2024 年航片与 2023 年区域影像可能存在沙脊迁移|
|塞多纳机场|48 km|15 个复核屋顶轮廓、铺装接边、灌木支撑、远处城区和红岩|
|奥林匹克礁岛|16 km|岸线、林下遮罩、根部支撑与低灌丛。水下低面只用于遮挡，不能用于测深|

### 发布

以已有的 detail 版本作为输入。下列命令把结果发布到新目录 review-context，已存在的输出会被拒绝。发布目录不独立持有体素归档，需保留原来的 scene 和 detail。

```bash
python3 tools/earth/survey_context.py models/Terrain/Regions/{baker-ice,imperial-dunes,sedona-airfield,olympic-rocks} --output review-context
p=models/Terrain/Regions/sedona-airfield/horizon
build/no-vsg-product/gui/native_earth/vsgraysim_earth --native-roam "$p/roam.json"
build/no-vsg-product/app/vsgraysim_scene_designer --scene-topic "$p/scene.topic.json"
```

在地球测试程序中替换为 inspect-roam.json 可检查附加近景。四区首机位均对应各自 Qt 工程的相机位置和注视点。两个宿主的视口宽高比、FOV 和叠层不同，前后应在各自宿主内比较。近景对照由同一新版执行程序分别加载两个配方，不能作为旧二进制的回归截图。

### 输入约束

1. 这条发布路径接收以原点为中心、朝北、正方形、1 m 显示格的局部图幅。需要可定位的 RGB 正射、裸地高程、大地水准面栅格和已有的地形烘焙结果。原始图幅边缘需要留出余量。不同垂直基准必须在发布前统一。默认命名适配本次美国样区。
2. sources/context 中的 n*.tif 为区域高程，tci-*.tif 为真彩色影像。按文件名排序，后读的有效像元优先。裁片至少覆盖半径 8020 m 的方形。可选 ortho.tif 为同航次概览，用到真实有效边缘，不能把放大后的像素当作新增测量。可选 horizon.tif 会同时启用 far-*.tif、horizon-geo.tif，远处真彩色补片为 horizon-*.tif。horizon.json 的 radius_m 可覆盖默认 24000 m，须为 80 m 的整数倍。输入同名 .url 记录出处。
3. 左右和前后四个扇区使用共用半径序列。内沿按原椭球高栅格采样，过渡带按有效掩膜到边缘的距离混合，远端扣除局部切平面曲率，再把最外边界交给全球瓦片裁切。地形和图像页在载入时构建并在多个视口间复用。当前每侧最多 50 万顶点，四侧颜色原图合计最多 48 MiB。该上限不含几何、mip 和设备临时内存。
4. 机库按已有结构 ID、局部中心和定向轮廓计算基础及铺装遮罩。树木按陆地、近红外、坡度、根部高差与建筑间距筛选。林下通过确定性种子补低矮灌丛。所有补植和接地色均为显示推定。正射影像内的原有投影没有全部剔除。移动建筑或重新编辑地形后需重烘焙，当前不自动跟随毁伤改写接地遮罩。
5. 材质 6 为原始权重，7 在此基础上复用线性细节图集，8 为外围各向异性采样及大尺度岩层。陡坡以垂直投影和实景材质补足纹理。体素归档、地形物理输入、机库 OBJ 和物理精度保持原样，外围及林下补植不新增可碰撞或可测量的实体。

### 从实测输入生成部件

在已有 horizon 发布目录旁生成新的 modeled 目录。默认地区工程不变。工具拒绝覆盖已有版本，继续迭代可指定 --output modeled-v2。

```sh
r=models/Terrain/Regions
python3 tools/earth/publish_procedural_world.py "$r"/{sedona-airfield,baker-ice,olympic-rocks,imperial-dunes}
p="$r/sedona-airfield/modeled"
build/no-vsg-product/gui/native_earth/vsgraysim_earth --native-roam "$p/inspect-roam.json"
build/no-vsg-product/app/vsgraysim_scene_designer --scene-topic "$p/inspect.topic.json"
```

| 层 | 所有者与输入 | 输出 |
|---|---|---|
|建模接口|VoxelEngine::ProceduralWorld 接收局部米制尺寸、角点地面高、坡度和种子|墙体附件、铺装与根部等带 UV 的显示部件。单独构建 lib/procedural_world 即可使用|
|离线处理|tools/earth/publish_procedural_world.py 读取图幅、楼体轮廓、地表权重、树冠及 config/earth/survey-procedural.json|区域下的 modeled/procedural.json 和按内容散列去重的 Regions/shared/procedural 材质。贴图、地形和 Python 不随 SDK 发布|
|引擎执行|TerrainImageryStream 和 ProceduralLayer 读取可选的 procedural_world 字段|按建筑或 64 m 格和材质聚合显示页。材质 9 使用地表图集和坡向沙纹、冰层、林下覆盖。没有字段的旧配方保持原路径|
|应用|地球窗口与 Qt 设计器读取同一场景和显示清单|使用 roam.json 和 scene.topic.json 观察全貌。近景用 inspect-roam.json 和 inspect.topic.json。两端保留各自视口比例和叠层|

该版本只在已登记的静态机库上生成围护构件。地面高度按已有 DEM 插值，墙板、门窗、檐口和根系为推定细节。铺装要求端面外 23 个横向探针中至少 72% 持续符合浅色硬地特征，遇到邻栋、非陆地或高差过大则缩短或拒绝。阈值针对本次航片校准，不能将硬地判断视为准确地籍分类。影像里的软阴影和铺装边缘仍可能保留。

树根读取已有树位，岩屑和冰屑按固定米制格、覆盖权重、坡度与支撑面筛选。地表材质随镜头距离衰减，近景附加页在 135 m、建筑页在 710 m 外按包围球裁剪。静态页不会随运行时损伤自动切割。建筑发生平移或旋转时跳过旧附件，需重新烘焙才能匹配新位置。部署保留源 horizon、detail、scene 目录和共享资源的相对位置。

### 后续建模

- 补充机库门前铺装边界、排水设施的实测轮廓和侧面照片。仅在有依据的范围替换航片重复屋顶与阴影。由同一配方发布显示表面和独立的物理输入，再验收碰撞与传感器。
- 树木以林分、林缘和林下层组织，根颈、落叶与碎石共享地表高度场和遮罩。优先使用原地分类点云，避免把高度推定当成逐株测绘。
- 崖壁与冰川补充侧向影像和同期高程。正射影像无法恢复悬挑和洞穴。后续需要验证视角跑出外围范围时的进一步分块流送。

数据入口见 [USGS 3DEP](https://www.usgs.gov/3d-elevation-program/about-3dep-products-services) 和 [Sentinel-2 L2A COG](https://registry.opendata.aws/sentinel-2-l2a-cogs/)。建模思路参考 [Houdini 几何投影遮罩](https://www.sidefx.com/docs/houdini/nodes/sop/heightfield_maskbyobject.html)、[HeightField Scatter](https://www.sidefx.com/docs/houdini/nodes/sop/heightfield_scatter.html) 及 [UE Runtime Virtual Texturing](https://dev.epicgames.com/documentation/en-us/unreal-engine/runtime-virtual-texturing-in-unreal-engine)。实现使用本地离线烘焙和 Vulkan 材质页，没有引入这些产品的运行库。
