# 高清体素目标与台北地表建模方案

在现有场景设计软件增加两个入口：“批量导入模型”和“生成地表专题”。操作者选择模型目录或地图范围，选定用途，确认少数无法自动判定的条目。后台完成资料整理、体素生成、质检和场景打包。现有仿真主控打开生成的 `.vsimscene`，显控继续通过既有平台、装备连接接收数据。

80 × 80 km 台北地球继续提供区域背景。建筑、树木和道路先在一个可验收的近景区域内做细。近景实体沿用现有占用、表面、碰撞、测量、断裂和检查点机制。

```mermaid
flowchart LR
    A[OBJ / GLB / FBX / VSG 与配套材质] --> C[自动预检与坐标归一]
    B[DEM / 影像与建筑、道路、树木数据] --> C
    C --> D[裁切、布置与体素生成]
    C --> E[待确认问题]
    E --> D
    D --> F[几何、材质及预算质检]
    F --> G[发布 .vsimscene 与生成报告]
    G --> H[地球测试与正式仿真]
```

## 高清模型导入

现有场景编辑器支持 OBJ、GLB、glTF、FBX、DAE、PLY、STL、3DS、VSG，并有后台准备流程。旧 IVE 和 OSG 资产先在模型工具中转换。现有体素化器会把原始表面按体素归属裁切，保留模型曲面和薄边的外观。批量流程复用这些能力。相关实现见 [场景导入面板](../gui/voxel/SceneAuthoringPanel.cpp)、[体素化器](../src/earth/NativeModelBake.cpp)和 [Assimp 导入](../lib/voxel_assets/AssetStream.cpp)。

| 步骤 | 后台自动处理 | 需要人工确认的情况 |
| --- | --- | --- |
| 收集源文件 | 读取模型、OBJ 的 MTL、贴图与 VSG 的外部 LOD 引用；展开节点变换，记录缩放、尺寸和依赖 | 缺失外链、单位或朝向不明、比例疑似错误。确认一次后按资产或资产组记忆配置 |
| 检查几何 | 检查退化面、断开部件、壳体闭合、法线与 UV；清理无效几何时保留硬边、UV 接缝和材质边界 | 发现原件破洞、玻璃或薄板语义不明，且会影响碰撞或破坏 |
| 生成占用与表面 | 对确认闭合的实体填充内部；对开口件使用表面占用并报告支撑覆盖。按实尺寸试算格距和预算，优先检查关键薄件和孔洞 | 强制格距超预算，或薄件在核准格距下丢失。报告候选格距及其影响，等待确认后继续 |
| 生成材质和预览 | 保留可读取的贴图、UV、法线及金属度/粗糙度等通道；记录降级和缺失通道。把原模型与体素生成结果并排预览 | 自定义着色器、贴图缺失，或外观误差超过该类资产的验收阈值 |

每个运行时目标保留一个逻辑身份。发布后由现有体素场景提供表面、碰撞和测量几何。外壳、窗缘、圆角等视觉特征由裁切表面保留，破坏后随其所属占用和碎块更新。截断面采用该占用的内层材质。显示表面和物理格距分别记录，薄板好看与薄板可独立破坏分别验收。

现行单模型限制为每轴最多 512 格、包围网格最多 400 万格，场景还受 256 个对象、1600 万格和表面顶点预算约束。导入器给出实际米制格距、网格规格、占用数、表面数和关键结构预检结果。自动格距仅用于已选用自动精度的任务，用户指定格距超预算时保留原设定并给出原因。大型目标可以先提高表面外观并保留原刚体。超过预算的全模型细粒度破坏要单独立项验证，首版保持现有格网和求解精度。相关限制见 [场景对象管理](../src/earth/VoxelScene.cpp)和[场景包说明](scene_package.md)。

## 自动生成台北地表

底图使用现有 Copernicus GLO-30 DSM 与 Sentinel-2B 影像。高程用于大范围地貌，影像用于地表底色。街区近景由独立来源提供建筑、道路和树木的几何与属性。工作区优先使用有来源的地面 DTM 或地面测量点。只有 DSM 时，先用建筑、水体、植被掩膜和周边地面约束识别受污染样点，标记推定区域；关键路段和建筑基面通过标高核验后才发布为物理工作区。通过插值或细分提高连续性时，保留源高程分辨率及其误差来源。

| 图层 | 优先输入 | 缺项时的自动处理 | 首版发布方式 |
| --- | --- | --- | --- |
| 建筑 | 分栋轮廓和楼高，或获准离线处理的分栋三维模型 | 有轮廓时按楼层数、同类楼高或当地样本生成外形和通用立面，逐栋标明高度和纹理来源；只有融合城市网格时先作对照，分栋与地面剥离通过质检后再编译 | 逐栋生成占用和外表面。轮廓与楼高来源的实体按外壳尺度做静态碰撞和遮挡；可进出、有真实孔洞或要结构破坏的建筑，另用可验收的墙、板和开口几何 |
| 道路 | 道路边界或中线、宽度、地面标高、路口及桥隧资料 | 按道路等级、车道数生成推定宽度，并由路网拓扑生成交叉口。按地面纵坡贴合，记录高程和范围缺口 | 普通路面随同一地形版本生成道路材质和遮罩，沿用地形碰撞。具备独立标高、覆盖范围和净空的桥面或隧道才作为分层独立几何编译 |
| 树木 | 台北市公开树点、物种、胸径与树高 | 缺少尺寸时按树种或定型模板推定。需要补植时，在可用植被掩膜内确定性布点，避开建筑、路面和水体，标注生成树木 | 根据树种复用树体模板。需要碰撞或测量时发布对应树干实体；树冠的视觉、光学遮挡和简化碰撞能力按模板分别登记、验收 |
| 山地与裸地 | 可信 DTM 或可核验的地面控制点；区域背景继续使用台北新 DSM | 按来源分辨率和坡度处理，沿可核验的山脊、河谷和岸界保留高程突变；重建地面标注推定范围 | 接入现有地形工作区和毁伤覆盖。单一高度表达无法容纳的悬空层或洞体单独用实体表示 |

适合先核查的来源包括台北都发局 2025 LOD1 分栋白模和南港局部整合网格。白模可用于分栋形状，整合网格可用于对照环境。离线处理和分发权限按数据条款逐项确认。现有 I3S 元数据声明的 EGM96 正高要转到工程使用的椭球高。 [台北都发局 3D 模型介接说明](https://historygis.udd.gov.taipei/urban/map/doc/%E8%87%BA%E5%8C%97%E5%B8%82%E6%94%BF%E5%BA%9C%E9%83%BD%E5%B8%82%E7%99%BC%E5%B1%95%E5%B1%803D%E6%A8%A1%E5%9E%8B%E4%BB%8B%E6%8E%A5%E8%AA%AA%E6%98%8E.pdf)

台北市树木分布资料包含位置、树种、树径、树高和调查时间字段，实际覆盖率和字段完整度按试验范围统计。 [台北市行道树及公园树木分布图](https://data.taipei/dataset/detail?id=7a49d00c-a5ff-4a6b-be9e-aaa6dc1ff7e8)

公开国道及省道中线可补充干线，城市街巷需另准备获准使用的道路矢量。用 OpenStreetMap 补齐时保留版本、署名和许可信息，桥隧层级按相对拓扑解释；需独立高程来源才能确定标高。 [国道及省道道路中线](https://data.gov.tw/dataset/73232)、[OpenStreetMap 许可](https://www.openstreetmap.org/copyright)、[道路层级字段](https://wiki.openstreetmap.org/wiki/Key:layer)

卫星影像给出底色和植被背景。街面近距离清晰度来自可授权纹理、建筑/路面几何及可复用材质。生成的砖墙、路面和树叶纹理在报告里标记为生成，避免与实地纹理混淆。

工作区中的普通道路把路面属性写入对应地表占用或其表面属性。地形编辑和破坏更新时，从同一版本的剩余地表重建道路覆盖；坑洞上方的旧路面和标线随地表移除。验收同时检查坑洞画面、接触和测距。可单独破坏的桥面、护栏及路缘石作为独立场景实体编译。

## 少量人工确认、快速加载与一致性

1. **一次配置，重复生成。** 场景模板记录区域、输入版本、用途和质量档位。矢量预处理中间层用 GeoPackage，影像和高程保留 GeoTIFF，三维资产继续用现有导入类型。归一化到工程地理锚点与 `east-up-south-metres`，同时保留原水平坐标系、垂直基准和转换信息。
2. **逐条标明数据来源。** 建筑、树木、道路及外部模型各有稳定 ID。楼高、路宽、树高、纹理、热属性和雷达参数分别标记为实测、来源给定、推定、生成或缺失。材质库可以提供有标记的仿真默认值，正式定量测量的参数必须另行核验。人工修正按 ID 记录为覆盖项，源数据更新时继续生效；冲突集中列出。
3. **后台增量编译。** 按模型和地图空间块分派有内存与并发上限的任务，独立进程隔离单个异常导入。缓存键包含依赖内容、模板、坐标系、生成器版本和分区。源文件变化时只重建受影响对象或地块以及必要的接缝邻区。过边界对象使用唯一身份和归属地，先取带邻边余量的数据再裁切，防止建筑重复、道路断开和树木叠置。
4. **复用场景包。** 有界工作区继续通过现有内容哈希资源、校验和原子提交发布。运行时从编译结果加载占用与材质。先验收一个有界物理工作区并分批上传显示资源，再扩展空间索引与块驻留。远近显示采用 LOD、实例复用和可见性裁剪，物理格距和碰撞求解设定固定。后台编译使用 CPU/GDAL，GPU 优先用于实际渲染和现有 GPU 测量，先通过分阶段计时定位瓶颈，再决定是否迁移烘焙步骤。
5. **在同一场景版本激活。** 同一近景工作区的可交互地面、实体、碰撞与传感器查询共同切换。跨块时由相机可用范围、运动体扫过范围和传感器测量范围共同确定预取；活动接触、待处理毁伤和曝光过程所需资源锁定。需要的权威数据尚未驻留时，对应测量或推进报告就绪状态，避免把背景命中或资源缺失算成有效结果。分页、检查点增量恢复和版本切换联验通过后，再扩大可交互区域。

生成报告同时列出可发布结果、待确认项和缺失范围。可选背景项失败时继续生成并报告缺口。必选物理或测量项失败时保留上个已发布版本。编辑器从报告可定位到对应对象或地块。正式发布需要检查许可证、坐标、测量启用范围和场景包依赖。

## 首轮实施与验收

| 顺序 | 交付 | 通过条件 |
| --- | --- | --- |
| 1. 高清目标 | 现有编辑器的批量导入、预检、质量档位和生成报告。选带贴图的 OBJ 和 IVE 各一件，样件涵盖闭合件与薄壳 | 地球测试程序多角度对看原件与体素件，检查轮廓、孔洞、薄边、法线和反光。输出真实格距及占用量。移除局部占用后，核对残留轮廓、碎块落地、碰撞与光学测距；保存重开后复检 |
| 2. 台北街区 | 优先核查南港软件园区约 1 × 1 km；从有合法数据且地面标高可核验的位置选约 256–512 m 的近景物理样区。兼顾一段树木道路、一个路口和相邻建筑 | 在台北 80 × 80 km 底图上看高空至街面连续镜头。检查楼基贴合、道路连续、树木避让、地面及实体遮挡。用地球测试程序同机位、同 UTC 的实拍对照；所有实体可用稳定 ID 追溯材料和几何来源 |
| 3. 运行与扩区 | 先走通场景设计、仿真主控、现有显控，再通过分区和共享资产扩大样区 | 首次加载、重复打开、局部重建以及跨区时，未受影响资产的 ID 与哈希稳定；加载失败可恢复；物理与测量结果在有效范围内随显示版本一致。冻结相机轨迹、UTC、分辨率、步长、设备与场景版本复测 |

验收分别记录离线冷/热生成耗时、包体、峰值内存和显存、首次可见与物理就绪时间，以及稳定渲染、分区切换帧、毁伤更新和完整仿真步的 P50/P95。渲染和完整仿真各自计时，附场景版本、数据覆盖率和失败项。立项阶段先取得样区基线，再设批量扩区预算。

## 南港 384 米道路样板

样板脚本 [build_taipei_street.py](../tools/earth/build_taipei_street.py) 复用 OSM 矢量和台北新数据。地面施工先用同一连续标高参考生成交会道路、路拱、约 2 米人行道、路缘高差和周边过渡，再生成体素表面。建筑沿地面布置，树木在绿地范围内生成并避让路面和建筑。道路、路缘、路面挖除及其光学几何使用同一个地形对象。

使用首轮样板的 OSM XML 快照，或准备覆盖 `121.6077,25.0507,121.6199,25.0607` 的新快照。Python 构建依赖 NumPy、SciPy、Shapely 2.1+、PyProj、Rasterio 和 Pillow。`--dtm-ellipsoidal` 接收已转 WGS84 椭球高的裸地 GeoTIFF。可选 `--surface-textures` 接收本地 `asphalt.jpg`、`paving.jpg`、`grass.jpg` 或 `soil.jpg`。本地验收使用 [Poly Haven 沥青](https://polyhaven.com/a/aerial_asphalt_01)和[混凝土铺面](https://polyhaven.com/a/concrete_pavement_02)的 CC0 颜色图，其余地表图层由脚本生成。OSM 矢量来源和各材质文件哈希记录在 `generation.json`。[OpenStreetMap 署名与许可](https://www.openstreetmap.org/copyright)

```sh
export VSGRAYSIM_TAIPEI_DATA_ROOT=/home/mte/EarthData/Taipei80km
python3 tools/earth/build_taipei_street.py \
  --osm build/taipei-urban/nangang.osm --data-root "$VSGRAYSIM_TAIPEI_DATA_ROOT" \
  --surface-textures build/taipei-street/materials --out build/taipei-street/rebuilt
build/scene_package pack build/taipei-street/rebuilt/street.vtopic.json \
  build/taipei-street/rebuilt/nangang-street.vsimscene
build/gui/sim_earth_gui_tests --scene-street-capture \
  build/taipei-street/rebuilt/baseline.vscene.json \
  build/taipei-street/rebuilt/nangang-street.vsimscene \
  build/taipei-street/rebuilt/inspection.json build/taipei-street/rebuilt-capture
```

在现有场景设计器中打开生成的 `.vsimscene`。拷贝时带上同名 `.vsimscene.data` 目录。样板以 2 米地面占用格控制损伤，1 米足迹间距表达平滑地表，约 0.19 米像素提供生成材质。现有裸地参考由 30 米 DSM 推定，道路宽度和断面采用来源属性与模板，建筑立面为生成外观。工程地形验收需补测关键标高。

## 南港 1 公里街区

[街区编译器](../tools/earth/build_taipei_district.py)把 1 × 1 km 工作区分成 16 个 250 m 地块。相邻地块共享同一份连续地面参考和道路断面。地面占用格为 2 m，建筑为 1.5 m，地表显示间距为 1 m。建筑与道路沿用 OSM 标识，树木在映射绿地内按分区种子生成。`--detail` 加入分层立面、细分树冠和来自 OSM 过街节点的滤波标线。楼高可能来自 OSM 明示高度、楼层数或建筑分类，具体来源见 `generation.json`。道路坡度、建筑立面、路面近景材质、树木及过街涂装是推定或生成，保留 30 m DSM 和 10 m Sentinel-2B 的源数据分辨率。

```sh
export VSGRAYSIM_TAIPEI_DATA_ROOT=/home/mte/EarthData/Taipei80km
python3 tools/earth/build_taipei_district.py \
  --osm build/taipei-urban/nangang.osm --surface-textures build/taipei-street/materials \
  --out build/scene-p012/nangang-release --detail
build/scene_package pack build/scene-p012/nangang-release/street.vtopic.json \
  build/scene-p012/nangang-release/nangang.vsimscene --terrain-pages
build/scene_package inspect build/scene-p012/nangang-release/nangang.vsimscene
```

同一输入重复生成会复用已有版本。道路宽度通过 `--edits` 传入，例如 `{"version":1,"road_width_m":{"way-1009542173":5.2}}`。相同生成器下，编辑会重新计算共享地面栅格，未改变内容的地块文件和模型文件由新版本复用。`district-manifest.json` 指向当前版本，各版本目录内含计算后的素材哈希、地块依赖、固定相机和可独立打包的专题入口。局部查询可用 `scene_package read-terrain <包> <min_x> <min_z> <max_x> <max_z>` 检查索引页命中。

可用 `--facade-subdivision 4` 对街道机位两侧的近景建筑做视觉细分。生成器按镜头和模型包围盒估算页开销，上限为 64 MiB。该档位将默认 1.5 m 建筑体素的显示间距细分为 0.375 m，碰撞继续使用原格距和占用。专题默认打开街区概览，同机位对照使用 `inspection.json` 的 `street-frontage` 镜头。

正式服务可通过 `--catalog` 加载项目根目录内的专题目录。把包路径填到项目的 `topic` 字段，Qt 和 B/S 即可打开同一草稿。发布记录固定基底指纹和当时的模型布设。主控使用发布 ID 启动对应版本，恢复历史会产生一条新草稿修订。

离线编译工作者可以共用一个支持 POSIX 文件锁与原子重命名的目录。提交时指定固定版本目录内的专题，避免任务等待时追随街区工作区的当前指针。其他编译依赖可重复使用 `--dependency` 声明。

```sh
district_revision=$(python3 -c 'import json; print(json.load(open("build/scene-p012/nangang-release/district-manifest.json"))["revision"])')
district_source=build/scene-p012/nangang-release/revisions/$district_revision
python3 tools/scene_cook_queue.py submit --project-root . --queue build/district-cook \
  --topic "$district_source/street.vtopic.json" --source-dir "$district_source" \
  --dependency config/earth/taipei-urban-context.map.json \
  --compiler build/scene_package --terrain-pages
python3 tools/scene_cook_queue.py worker --project-root . --queue build/district-cook \
  --compiler build/scene_package --node cpu-01 --once
python3 tools/scene_cook_queue.py status --project-root . --queue build/district-cook
```

实际仿真进程由服务的本机队列启动。`VSGRAYSIM_WORLD_WORKERS` 控制同时驻留的进程数，`VSGRAYSIM_WORLD_LOADS` 控制同时加载的进程数。用 `GET /api/v1/scheduler` 查看活动进程和等待时间。

## TB 城区资产样板

[build_taipei_city_asset.py](../tools/earth/build_taipei_city_asset.py) 根据本地 TB 资产随附的 UTM 定位，选取连续的 1536 × 1536 米城区。脚本保留建筑的网格、法线、UV 和颜色贴图，按 256 米块生成现有格式的体素对象。地面高度使用台北新 GLO-30 DSM。TB 地面贴图根据原资产的 UV 定位，在城区边缘过渡到 Sentinel-2B；建筑用 TB 原地面与新 DSM 的局部高度差配准。道路和植被在本样板中来自地表影像。

```sh
export VSGRAYSIM_TAIPEI_DATA_ROOT=/home/mte/EarthData/Taipei80km
python3 tools/earth/build_taipei_city_asset.py \
  --data-root "$VSGRAYSIM_TAIPEI_DATA_ROOT" --out build/taipei-tb-city
build/scene_package pack build/taipei-tb-city/aerial.vtopic.json \
  build/taipei-tb-city/taipei-tb-city.vsimscene
build/gui/sim_earth_gui_tests --scene-topic-still \
  build/taipei-tb-city/taipei-tb-city.vsimscene build/taipei-tb-city/aerial.png
```

建筑块使用 3.2 米占用格，地形使用 4 米占用格。网格型对象使用 `source_clipped` 时，`source_atlas_tile_texels` 可设为 4–10，默认 10。该设置只限制每块表面图集的采样尺寸，样板设为 6 以适配现有场景内存与后台加载预算。城市包可从地球测试程序重开，保存或转移时带上同名 `.vsimscene.data` 目录。

## 高清正射影像与裸地高程海岸样板

### 换地区构建与近景细化

`tools/earth/build_terrain_region.py` 读取地区 JSON。配置声明 DTM 或 DSM、垂直基准、影像分辨率、经纬度锚点、占用格距以及地球上的局部范围。输入路径相对 `--data-root` 解析。正高需提供对应大地水准面格网，已有椭球高直接使用。海岸配方另填海面基准和海陆判断阈值，内陆配方可关闭海面。发布目录包含可编辑地形场景、原生显示包、分级影像页和带输入哈希的来源回执。场景范围与外围过渡范围分别记在 `authoring_bounds_xz_m` 和 `bounds_xz_m`。

```sh
python3 tools/earth/build_terrain_region.py config/earth/kaikoura-terrain-region.json \
  --data-root models/Terrain/Regions/kaikoura/sources \
  --earth-map models/Terrain/Regions/kaikoura/earth/coastal-video.map.json \
  --out build/reusable-terrain/kaikoura-rebuild

python3 tools/earth/build_terrain_region.py config/earth/taipei-terrain-region.json \
  --data-root "${VSGRAYSIM_TAIPEI_DATA_ROOT:-/home/mte/EarthData/Taipei80km}" \
  --earth-map config/earth/global-voxel.map.json --out build/reusable-terrain/taipei
```

用 `--model-manifest` 可发布同一地理锚下已整理好的建筑、树冠模型及风动挂点，各组可编辑场景随包保存。原始点云与建筑轮廓先由地区适配工具处理成模型清单。凯库拉的采集记录为数据目录旁的 `kaikoura-wide-source.json`，台北的数据目录内含 `provenance.json`。

```sh
python3 tools/earth/refine_terrain_region.py models/Terrain/Regions/kaikoura/base \
  --retain-roam models/Terrain/Regions/kaikoura/detail/cooked/roam-kaikoura-1km.json \
  --roads models/Terrain/Regions/kaikoura/detail/roads/roads.json \
  --footprints models/Terrain/Regions/kaikoura/detail/sources/buildings.geojson \
  --vegetation config/earth/terrain-grass-profile.json \
  --replace-grass models/Terrain/Regions/kaikoura/detail/grass-cooked/display.json \
  --out build/reusable-terrain/kaikoura-refine-check
build/gui/sim_earth_gui_tests --native-roam models/Terrain/Regions/kaikoura/scene/roam.json
```

细化阶段可直接使用新构建的地区，也可用 `--retain-roam` 沿用同锚点和同范围的建筑、树木、道路及相机。道路遮罩也接受 GeoJSON 路面多边形。`--cover` 可提供同地区的分类 GeoTIFF，编号 0–4 为土壤、植被、岩石、岸滩、硬化地面，255 为缺测。粗糙度和孔隙率生成带过滤的线性材质页。航拍底色和物理材质取各自的源。草丛由分类遮罩推定，近景和远景共用种植点及两个几何层级。粗于 1 m 的影像用地表材质表现植被覆盖，构建回执注明跳过草丛摆放。

凯库拉半岛样板覆盖 1 × 1 km，中心为南纬 42.415092°、东经 173.696425°。地表颜色来自 LINZ 发布的 2023 年 5 cm 正射影像，地形来自 2022 年 1 m LiDAR 裸地 DEM。`prepare_coastal_terrain.py` 对裁切范围、原始瓦片 SHA-256、陆地影像覆盖和高程起伏留档。它用 NZGeoid2016 将 NZVD2016 高程换到椭球基准。样板用 −0.4 m NZVD2016 作为代表性平均海面。原始高程用于推定海陆，潮位观测和水下测深需要独立数据。影像边缘的有限补色单独记录。 [LINZ 正射影像](https://nz-imagery.s3.ap-southeast-2.amazonaws.com/canterbury/kaikoura_2023_0.05m/rgb/2193/collection.json) · [LINZ LiDAR DEM](https://nz-elevation.s3.ap-southeast-2.amazonaws.com/canterbury/kaikoura-and-waimakariri_2022/dem_1m/2193/BT27_10000_0505.json)

按 200 米地块发布时，每块保留 4000² RGB 贴图和 1 m 高程表面采样。占用、碰撞、地形编辑继续使用现有地形对象，本样板占用格为 5 m。`terrain-coast-cap` 直接采样地形高程，沿水下截线裁切显示表面，消除占用格侧壁带来的方块。`terrain-imagery` 为漫游档案更换显示纹理，两个纹理档位共用几何页。地球测试窗口根据相机覆盖率选择贴图档位。海浪随时间刷新，空格键切换暂停与继续。

```sh
python3 tools/earth/prepare_coastal_terrain.py \
  --dem <LiDAR-DEM.tif> --ortho <tile-one.tif> --ortho <tile-two.tif> \
  --geoid <nz_linz_nzgeoid2016.tif> --dem-spacing 1 --ortho-spacing .05 \
  --center 173.696424563 -42.415092194 --cell 5 --sea-level=-0.4 --water-cut .12 \
  --utc 2026-12-08T00:00:00Z \
  --name 凯库拉半岛海岸 --provenance <source-manifest.json> \
  --earth-map config/earth/global-voxel.map.json --out build/coastal-hd-terrain/kaikoura
build/vsgraysim_native_export scene build/coastal-hd-terrain/kaikoura/coast.vscene.json \
  build/coastal-hd-terrain/kaikoura/coast-proxy.vxdraw
build/vsgraysim_native_export terrain-coast-cap build/coastal-hd-terrain/kaikoura/coast-proxy.vxdraw \
  build/coastal-hd-terrain/kaikoura/coast.vscene.json build/coastal-hd-terrain/kaikoura/coast-cap-proxy.vxdraw
build/vsgraysim_native_export terrain-imagery build/coastal-hd-terrain/kaikoura/coast-cap-proxy.vxdraw \
  build/coastal-hd-terrain/kaikoura/imagery.json build/coastal-hd-terrain/kaikoura/coast-cap-hd.vxdraw
build/gui/sim_earth_gui_tests --native-roam build/coastal-hd-terrain/kaikoura/roam.json
```

### 吉斯伯恩与静冈海岸样板

两处样板各覆盖 1 × 1 km，使用同一套海岸体素发布流程和 5 m 物理占用格。吉斯伯恩凯蒂海岸使用 LINZ 2025 年 5 cm 正射影像、2023 年 1 m LiDAR 裸地高程和 NZGeoid2016。静冈沼津志下海岸使用 VIRTUAL SHIZUOKA 的 20 cm 正射影像、0.5 m 裸地网格和 GSIGEO2011。地表显示采样分别为 1 m 和 0.625 m。航拍中的建筑和道路保留在地表，独立三维建筑需另接模型清单。 [LINZ 正射影像](https://data.linz.govt.nz/layer/123765-gisborne-005m-urban-aerial-photos-2025/) · [LINZ 裸地高程](https://data.linz.govt.nz/layer/115847-gisborne-lidar-1m-dem-2023/) · [VIRTUAL SHIZUOKA](https://www.geospatial.jp/ckan/dataset/shizuoka-2019-pointcloud)

样板的本地数据根目录为 `models/Terrain/Regions/<region>/sources`。各目录的 `source.json` 记录原始瓦片地址。LINZ 裁取原始像元窗口，静冈将原始 XYZ 和 TIFF 配合对应的世界文件整理成 EPSG:6676 GeoTIFF。发布后的 `terrain/provenance.json` 记录输入文件哈希、显示格距、海岸基准和实际覆盖。

```sh
for region in gisborne shizuoka; do
  python3 tools/earth/build_terrain_region.py "config/earth/${region}-terrain-region.json" \
    --data-root "models/Terrain/Regions/${region}/sources" \
    --earth-map "models/Terrain/Regions/${region}/earth/earth.map.json" \
    --out "build/regional-pair/${region}-rebuild"
done
build/gui/sim_earth_gui_tests --native-roam models/Terrain/Regions/gisborne/scene/roam.json
build/gui/sim_earth_gui_tests --native-roam models/Terrain/Regions/shizuoka/scene/roam.json
```

本机验收包的漫游入口还引用各自的 `earth/earth.map.json`。外围高程来自 Copernicus GLO-30 和配套水体掩膜。吉斯伯恩外围使用 LINZ 10 m 卫星影像，静冈外围使用日本国土地理院的航空影像瓦片。两处外围图层只供显示，原始补充数据保存在 `models/Terrain/Regions/shared/coastal-context`，实拍与运行日志在 `build/regional-pair`。 [Copernicus DEM](https://registry.opendata.aws/copernicus-dem/) · [LINZ 影像](https://nz-imagery.s3.ap-southeast-2.amazonaws.com/new-zealand/new-zealand_2025-2026_10m/rgb/2193/collection.json) · [日本国土地理院图层目录](https://maps.gsi.go.jp/development/ichiran.html)

### 从测绘图层生成精细地形

先用 `build_terrain_region.py` 发布地形和正射页，再运行 `build_terrain_details.py`。更换地区时使用该地区的基础包、源数据和细化配方。建筑和道路输入采用带坐标系的 GeoJSON，表面高度输入采用与裸地 DTM 同一高程基准的 DSM，也可直接使用离地高程 GeoTIFF。已有实测建筑高度可由配方的 `height_field` 指定。道路宽度从中心线附近的正射影像截面估计，低置信路段保留原图。海岸样板可另外指定外围实测 DTM 和对应大地水准面，建立显示用的平滑过渡。

```sh
python3 tools/earth/build_terrain_details.py config/earth/gisborne-terrain-detail.json \
  --region models/Terrain/Regions/gisborne/scene \
  --data-root models/Terrain/Regions/gisborne/sources \
  --out models/Terrain/Regions/gisborne/detailed-rebuild

python3 tools/earth/build_terrain_details.py config/earth/kaikoura-terrain-detail.json \
  --region models/Terrain/Regions/kaikoura/base \
  --data-root models/Terrain/Regions/kaikoura/sources \
  --out build/terrain-workflow-repeat/kaikoura-rebuild

build/gui/sim_earth_gui_tests --native-roam models/Terrain/Regions/gisborne/detailed/roam.json
```

新西兰地区可用 `fetch_linz_terrain_details.py` 按基础包的范围取 LINZ 建筑、道路和公开 DSM。输出 GeoJSON、GeoTIFF 和来源回执。若 DSM 由多块覆盖，可先整理成同基准的 GeoTIFF 或 VRT，再填写地区配方。

- 建筑轮廓使用测绘图层，屋顶高度由实测表面高程拟合，屋面颜色取正射影像。墙面、门窗、板缝和收边属于程序化外观。缺乏有效高度支持的轮廓留在验收报告中。
- 路面保留原正射颜色和可辨识的标线，按推定路缘生成显示材质。道路层位和路基继续使用基础地形。岸边潮湿条带为显示材质，外围海岸在共同椭球高基准上接入测绘地形。
- 林地用表面高程、植被颜色和避让范围确定植被区域。独立树木带风动绑定，补充林冠按页组织为显示几何。树种、枝叶形状和树皮是程序化资产。
- `roam.json` 加载完整显示包。`detail.vscene.json` 是可编辑入口，`editor-sectors.json` 列出分区编辑场景，全部建筑和独立树木都可按区加载。分区沿用当前每个场景 256 个对象的上限。`detail-report.json` 记录输入哈希、格距、拟合覆盖、风动和发布路径。地形碰撞格距沿用基础包。

### 整区地物识别与立体化

在地区配方中加入 `recognition` 即可启用离线地物识别。不需要给每栋楼、树或汽车写配置。基础包保存正射页、裸地高程、地理锚点和同网格的陆地掩膜。识别模块从这些原始图层取样，避免阴影、云和相机视角干扰识别。可选的 DSM 必须和 DTM 使用同一个垂直基准。配方接受独立的 GeoJSON 和 OpenStreetMap 的 `.osm` 范围提取文件；提供独立图层时优先使用该图层。车、树、桥、草、水分别使用自己的证据规则和预算。

| 地物 | 识别依据 | 发布行为 |
|---|---|---|
| 建筑 | 矢量轮廓加 DSM 或楼高字段。没有轮廓时，可从高出地面、近似平整且非植被的连通区域提取候选。 | 有高度支撑的建筑发布为体素结构，屋面使用原始正射照片。住宅与大体量厂房采用不同的推定立面，檐口、窗台由显示层补充。`unmapped_buildings` 默认为 `review`，也可配置为 `publish`。 |
| 道路 | 道路矢量及原始影像中可辨认的路面。 | 复用现有地面起伏，保留实际可辨认的路面颜色和标线。桥面采用独立的原图校正贴图。 |
| 水系 | 水域多边形、海岸掩膜和正射影像。内陆水面使用 `level_local_m` 或从 DTM 岸线拟合。 | 接海河段复用现有水面运动，按实拍样本估计河口、近岸和海域的显示水色。其余支持充分的水域生成限定在岸线内的显示水面。水深、流速和潮位需另供测量。 |
| 桥梁 | 先在正射影像确认连续桥面和两侧边界，再核对桥梁线、DSM 桥面曲线或 `deck_local_m`，并检查纵坡和离地净空。 | 桥面与护栏发布为静态体素结构。桥头沿相连的测绘道路接入实测地面。桥侧收口限定在有 DTM 和陆岸掩膜支持的接坡段，只修饰露出的桥侧。 |
| 草地 | 正射植被颜色、地表坡度，以及可用的 DSM 与 DTM 之差。 | 开阔草地生成两级显示草簇。验收配方暂停生成三维树木，正射影像里的原有植被仍随地表显示。 |
| 汽车 | 可选的本地 OBB 模型在重叠正射瓦片上识别带方向的车辆框，结合地表掩膜和建筑、水面排斥，再消除跨瓦片重复框。 | 按影像里的方向、大小和颜色生成通用车身，补轮胎、轮圈、车窗和灯具。显示贴图仅在已生成车辆的旧车纹范围内用周围像素修补。车高按车型范围估计，车辆进入漫游显示。缺少模型时，近路的可疑高程凸起进入复核。 |

运行同一个 `build_terrain_details.py`，更换基础包、数据根目录和地区配方即可。静冈样板使用 DTM 和影像验证缺测降级，吉斯伯恩和凯库拉配有独立 DSM。吉斯伯恩河口的 320 米补充样板把真实跨河桥带入测区。

```sh
python3 tools/earth/build_terrain_details.py config/earth/gisborne-terrain-detail.json \
  --region models/Terrain/Regions/gisborne/scene \
  --data-root models/Terrain/Regions/gisborne/sources \
  --out models/Terrain/Regions/gisborne/semantic-rebuild

build/gui/sim_earth_gui_tests --native-roam models/Terrain/Regions/gisborne/semantic/roam.json
```

### 地面去阴影与近景草地

在地区细化包上运行 `refresh_terrain_ground.py`。它用道路及地表分类、建筑轮廓和可用的 DSM／DTM 高差限制去阴影范围，在各影像页共用的坐标网格上估计补光量，保留已有的影像分辨率。水面、已重建的桥面走廊及亮色标线有保护规则。单幅影像的遮阴与深色材质存在歧义，输出是底色估计。建筑实时投影由引擎计算。

```sh
python3 tools/earth/refresh_terrain_ground.py \
  --region models/Terrain/Regions/gisborne/river-base \
  --published models/Terrain/Regions/gisborne/river-semantic \
  --recipe config/earth/gisborne-river-terrain-detail.json \
  --exporter build/vsgraysim_native_export \
  --out models/Terrain/Regions/gisborne/river-semantic/relit-ground
```

发布时将漫游入口的 `terrain_imagery_tiers` 指向生成的清单，`voxel` 指向同目录的 `with-ground-detail.vxdraw`。保留 `ground_source_imagery_tiers` 和 `ground_source_voxel` 作为再次生成的输入。已有建筑档案按建筑清单升级不透明材质，保留玻璃和已有几何。更换地区时使用对应的基础包、细化包与配方。

植被从原正射页和陆地高程统一识别。道路、建筑、水体和已有桥面作为排除范围。共用坐标网格合并小遮阴缺口，较大的裸地和道路孔洞保留。影像即可生成短草地，采用同基准的表面与裸地高程时，还可为高草和低矮灌丛估计植被高度。`vegetation/coverage.tif` 四个波段依次保存覆盖率、类别、按 5 米归一化的冠层高度与分类置信度；冠层形态属于显示估计。面积、网格与资料来源记录在回执中。

草地细化使用局部影像的色彩与纹理、裸地坡度以及坡面朝向。坡向随地理锚点所在半球解释，作为小幅调整覆盖率与草高的条件。陡坡还需通过影像和局部高程起伏检查。以相同输入处理新地区即可适配不同地形，报告按小于 8°、8–24°、大于等于 24°汇总草地面积、平均覆盖率和推定草高。

Vulkan 地形视口读取带页间采样边的植被覆盖图集。远处由地表材质维持连续覆盖，近处生成离地草冠，再用细草叶表现冠层的起伏和轮廓。草冠使用局部视差和遮光，和草叶一起写入深度。草叶由顶点着色器在共享网格上按地面采样生成，减少级别时使用同一批稳定位置的子集。灌丛也由覆盖区生成连续冠层。地形与建筑体素继续按原场景发布。

共享草冠材质采用中性明暗、切线法线和高度数据。场景颜色来自地区正射影像。打包文件和来源哈希放在 `models/Terrain/Regions/shared/vegetation`。清单可引用本地材质，未填写时由引擎生成后备细节。 [Poly Haven Leafy Grass](https://polyhaven.com/a/leafy_grass)

近景草叶引用相邻高程采样，让根部边缘贴合坡面，并给显著坡面上的叶片较小的下坡方向偏移。草冠使用真实坡面法线混合地表与坡侧的细节投影，减少陡坡贴图的纵向拉伸。

地表精化也从已登记的建筑轮廓和铺装范围生成米制边界。在近墙和铺装边缘，草地覆盖率和草高逐渐减小，较高的冠层留出更大的水平间距。植被与地面在同一套带采样边的页面上读取边界，草叶的根和叶尖都受限制。只有已经重建成三维建筑的轮廓参与墙脚环境遮光。该处理保留原正射底色、道路标线与实时直射阴影。新地区可使用同一流程生成边界页，轮廓和铺装范围的精度取决于输入资料。

草冠的日照遮挡按实际接收面的坡度修正每个阴影采样，避免近地视角出现规则暗带。草冠高度使用世界坐标上的连续随机变化，叶片材质混合两个方向的采样来减弱大面积重复。

草冠把上表面的法线用于光照，贴地掠视时保持同一朝向。使用同机位的底色、法线和直射光输出可核对暗斑来源。

地表材料第 4 版从正射底色、裸地坡度和已有地表分类推定裸土、裸岩覆盖。可选的分类栅格优先提供裸岩证据。草在有证据的裸土、裸岩边缘逐渐降低高度和覆盖率。墙脚、铺装、桥面保护区沿用已有逻辑。边界图集 RGB 仍表示三种米制距离，Alpha 存储有符号的地表权重，128 为中性、低值为裸土、高值为裸岩。地表遮色仍采用本区正射图，近景叠加土粒、岩屑、粗糙度和沿坡面的法线细节。岩石形态属于材质细节，裸地高程和实测范围沿用地形数据。

对于已有细化场景，使用上面的 `refresh_terrain_ground.py` 命令并省略 `--exporter` 即可单独发布第 4 版材质。漫游配置更新 `terrain_imagery_tiers` 指向新包，场景继续引用原体素档案。换地区时提供该地区的基础包、细化包与区域配方，生成报告包含裸土、裸岩证据面积和草土过渡面积。

贴地时在原有稳定草叶采样点之间补充多叶草簇。长短、弯曲和朝向由地表高度与世界坐标共同决定，随距离衰减后由连续草冠和地表覆盖接续。草叶受场景风矢量和时间驱动，根部定位在地面高程，叶尖按风速控制弯曲和侧摆。前一帧使用当时的风场计算运动矢量，同样受铺装和建筑距离约束。只有草叶绘制启用薄叶透射，逆光颜色由叶尖厚度与太阳可见性控制。

`recognized-features.geojson` 可在 GIS 中核对识别位置、采用的证据和状态。`recognized-vegetation.tif` 中 0 是其他区域、1 是草地，启用树木模块时 2 表示有树冠证据的区域。`detail-report.json` 记录输入哈希、生成数量和审核数量。桥梁和建筑进入可编辑分区，地形占用沿用基础包。编辑场景使用小尺寸贴图预览，OBJ 几何和 UV 保持一致，漫游使用完整贴图页。草、河面补片和航拍车辆是漫游显示层。

高分辨率样板在发布前按正射影像重新校核几何。桥梁分别估计左右桥缘，让护栏、桥面几何和沿桥纹理使用同一组截面。建筑仅在屋檐边缘和 DSM 都支持时平移轮廓，并记录 `photo_registration`。车辆按检测框保留长宽，车顶和上部车身使用同一坐标中的照片采样，四轮接触点来自地面高程。楼体立面、车辆侧面和型号仍由通用资产近似。

可选的 `appearance_sources.source` 用于有专门资料的街段。立面按稳定建筑 ID、墙面朝向和照片四角绑定，遮挡区融回已有立面材质。匹配的车辆 GLB 按稳定车辆 ID 放置，保留原模型窗框、轮圈及灯具，依据航拍长宽、方向和测绘路面调整实例。吉斯伯恩河口由该配置选用两处实拍街侧立面和六辆车身类型匹配的资产，来源及许可随场景发布。桥面和两端接坡在地形坐标中直接投影同一份正射影像，桥头附近沿用原标线像素。

有照片支持的建筑使用更密的显示采样和分块纹理预算。碰撞继续使用原始体素格距。被树木和车辆遮挡的区域按同高度的可见材料色调补底。

地形详情包使用 `terrain_water_appearance.py` 生成 `water-appearance.json`，并通过漫游配置中的 `water_appearance` 加载。源正射影像缺失、近岸混有陆地、高光过强的像素不参与估计。GPU 在同一水面光照中采样局部水色，离开影像支持范围后过渡回开放海面。该文件记录输入采样统计与显示反射率估计，水体模拟的吸收、散射系数和基准高程沿用场景参数。

桥下正射影像修复从已登记的桥面轮廓和高程出发，处理桥面投影内低于桥面的坡地。对高架物的正射偏移，只有与桥面高程相符且连续相接的 DSM 区域才进入边缘修复。相邻原图提供补片纹理，已识别道路、凸起的植被和无有效影像的区域不作为补片来源。补片在同一地理坐标下跨瓦片采样。桥面贴图仍直接取原影像，接平处保留路面标线。生成报告记录修改的地形影像像素数量。

可选的 `water.river_display_gain` 用于实拍校准过的河段。按同一曝光下的正射影像与渲染色样拟合显示 RGB 增益，近岸和海域沿用各自的色样。水面保留实时光照、倒影和波纹，实拍色样可作为固定机位下的验收基准。

启用 `ground_material_detail` 后，地面继续读取原有颜色页。沥青、建筑旁铺装和草地分别使用按世界距离过滤的法线与粗糙度细节。支持该特性的 Vulkan 设备为这些颜色页启用至多 8 倍各向异性过滤。铺装候选来自建筑轮廓附近的低坡、低饱和像素，已识别车道内部继续按路面处理。边界法线提供贴地接缝阴影。道路附近经植被图层确认的草地可发布短草簇及简化层级，采样颜色来自本区正射影像。

已有场景可以单独生成新版材料页。省略 `--exporter` 时只生成材料。指定导出器时可发布 `with-ground-detail.vxdraw`，增加道路旁显示草簇和低路缘。路缘只跟随正射影像中连续可辨认的亮边，桥梁附近继续沿用桥梁工程数据。路缘高度是显示推定值，原始场景占用和碰撞数据可继续复用。

```sh
python3 tools/earth/refresh_terrain_ground.py \
  --region models/Terrain/Regions/gisborne/river-base \
  --published models/Terrain/Regions/gisborne/river-semantic \
  --recipe config/earth/gisborne-river-terrain-detail.json \
  --out models/Terrain/Regions/gisborne/river-semantic/ground-detail-review \
  --exporter build/vsgraysim_native_export
```

启用车辆检测需要本地安装 Ultralytics，并把自己的 OBB 权重配置为 `vehicle_detector.source`。样板使用 Ultralytics 官方 YOLO11n-OBB 权重存入 `models/Terrain/Regions/shared/recognition/`，它不进入项目源码和运行时。正式分发须按所用权重与运行库的许可配置，执行时只读取本地文件。建筑、树草、桥梁、水体的处理与该模型独立。 [YOLO11 OBB](https://docs.ultralytics.com/models/yolo11/) · [Ultralytics 许可](https://www.ultralytics.com/license) · [OpenStreetMap 数据署名](https://www.openstreetmap.org/copyright)

## 倾斜摄影外部样片

香港浅水湾用规划署公开的航摄 OBJ 瓦片。导入器读取官方网格索引和瓦片内部变换，在同一局部米制坐标中裁切三角形并插值保留 UV。样片清单记录原始压缩包哈希、数据来源、坐标高程基准、覆盖和每个瓦片的格距。台北官方 IntegratedMesh I3S 也能按同一清单进入编译。 [香港数据目录](https://data.gov.hk/en-data/dataset/hk-pland-pland1-3d-photo-realistic-model) · [香港数据使用条款](https://data.gov.hk/en/terms-and-conditions)

`vsgraysim_native_export oblique SAMPLE.json OUTPUT_DIRECTORY` 生成两份同地理锚的原生快照。`current.vxdraw` 提供当前地球底图的锚和环境。`reality.vxdraw` 同时保留源网格纹理和由同一源编译的表面体素，两者共用对象 ID。常规原生查询优先画体素，`--triangle-primary` 切换到原始网格。实景样片只验证外观与几何表面，正式地面高程、可通行性和建筑实体仍需合适的测绘资料。

浅水湾样板用下面四个官方压缩包和网格索引。准备脚本依赖 NumPy、Pillow 和 pyproj。现有纹理解码预算下，导入版将 8192² 源照片缩至 4096²。原照片中的日照和阴影会随纹理保留。

```sh
python3 tools/earth/prepare_hongkong_oblique.py \
  --out build/coastal-sample/source --index /path/to/GridIdx_OBJ.csv \
  --bounds-hkgrid 838125 810875 838375 811125 --anchor-ellipsoid-m -2.396 \
  --vertical-note 'Local HKPD 0 tie; no surveyed tide or bathymetry' \
  --maximum-texture-edge 4096 \
  /path/to/tile_35_7_OBJ.zip /path/to/tile_36_7_OBJ.zip \
  /path/to/tile_35_8_OBJ.zip /path/to/tile_36_8_OBJ.zip
build/vsgraysim_native_export oblique build/coastal-sample/source/sample.json \
  build/coastal-sample/export
```

沿海样片可用 `vsgraysim_native_export scene` 预先编译海面和天气，将产物路径写入清单的 `environment_snapshot` 字段。锚点必须与摄影测量地块一致。导出器共用该环境供三路对照。沙滩和岸坡来自摄影测量，实时海面采用引擎海洋。下一地块只要裁成同样的东、天、南局部米制坐标，并生成 `vsgraysim-oblique-patch-v1` 清单，即可复用编译与验收工具。可设置每瓦片的 `visual_subdivision` 调整表面显示格距。

`tools/earth/compare_oblique_photogrammetry.py PLAN.json OUTPUT --device "<显卡名>"` 用地球测试程序生成同相机、同 UTC、同曝光的三联图和独立的 GPU 与读回计时。对于完整覆盖的替换地块，把 `earth_map` 和 `mask_earth_patch` 放进对照计划，背景地球仅在原始网格和体素两张图中裁掉重复覆盖。保留每帧回执和来源署名。两个采集路径都可从现有地球程序的 `--native-flight` 入口复现。

Coolum Beach 的 I3S 1.7 接入保留原始 JPEG 瓦片，用 AUSGeoid2020 将 AHD 地面标高换算到椭球基准。官方 2 cm 标称对应高分辨率采集区。直接观察精度还取决于请求的 I3S 层级和表面方向。250 m 概览使用中间层，100 m 近景用源叶节点。 [市政数据和许可](https://www.arcgis.com/sharing/rest/content/items/0fd7e0aef70c4e8585a851b4d73cac2d/info/metadata/metadata.xml?format=default&output=html) · [AUSGeoid2020 格网](https://cdn.proj.org/au_ga_AUSGeoid2020_20180201.tif)

```sh
python3 tools/earth/prepare_sunshine_coast_i3s.py \
  --ausgeoid2020 /path/to/au_ga_AUSGeoid2020_20180201.tif \
  --center -26.53555 153.09555 --bounds -96 -20 4 80 \
  --max-depth 10 --asset-span 48 --voxel-cell-m .5 --visual-subdivision 2 \
  --output build/coolum-detail
build/vsgraysim_native_export oblique build/coolum-detail/sample.json build/coolum-export
```

近景可给对照脚本指定 `--size 2560 1440` 或 `--size 3840 2160`，并保留原始每帧分辨率。用 `merge_coolum_detail.py OVERVIEW.json DETAIL.json OUTPUT` 拼接两级数据。外围显示网格按精细瓦片的边界高程续接，保留原有 UV，精细区沿用原始文件。

对于带摄影贴图的静态实景，可在清单对应 `assets` 条目写入 `"visual_surface_texels": true`。烘焙时按表面切向保存 4×4 颜色采样，绘制时从体素命中位置读取；远处随像素覆盖范围过渡到已有格均色。专用图集按当前视口选取可见的近景块，并复用已驻留数据。这是显示属性，物理体素和射线求交轮廓单独管理。数据源贴图间距、显示格距和图集采样密度分别记录。

## 旺角官方单体模型与街面实测

旺角 750 × 600 米场景在同一个东、上、南坐标系里合并航摄背景和官方单体 glTF。图幅 `11-NW-19B` 的单体模型用于汇丰银行、恒生银行和港铁入口。发布清单记录每个单体的编号、转换前后包围盒及沿街高程的估计偏移。导入保留源贴图与屋顶、立面、出入口形状，街面保留原航摄数据。源贴图的采集光照可能随资产进入画面。 [香港单体化模型下载](https://data.gov.hk/sc-data/dataset/hk-landsd-openmap-3d-visualisation-map-individualised-models)

`prepare_display_patch.py` 按单体轮廓和高度区间剪去重复航摄面，保留原地面。它写出用于局部烘焙的 `patch.json`、原始对象换版清单 `replacement.json` 和用于对照的 `generated-assets.json`。使用 `vsgraysim_native_export oblique` 烘焙局部内容，再用 `compose-display-patch` 合并回原 `.vxdraw`。最终 `semantic.voxel.vxdraw` 使用体素单体，`semantic.reference.vxdraw` 使用相同单体的源网格，两份档案复用同一片体素背景。`compare_rebuilt_street.py` 在地球测试程序按固定机位对照，`--native-roam` 可打开现场漫游。上述产物用于显示验收，物理和碰撞场景仍由原有仿真工程管理。

现有 [弥敦道程序化道路](../config/earth/mongkok-semantic-street.json) 和 [程序化立面方案](../config/earth/mongkok-semantic-buildings.json) 用于评估独立材质与重新光照。道路中线、建筑轮廓和楼高来自官方数据，路面断面、横坡、窗框和幕墙样式按规则生成。要求还原现场的场景优先使用可核对的原始单体、街面点云和现场影像。地政总署的移动测绘数据提供 LAS 和街景 JPEG，具体路段按覆盖索引核对。 [香港地政总署移动测绘数据](https://www.landsd.gov.hk/sc/survey-mapping/mapping/3d-mapping.html)

## AccuCities 伦敦城区验收

[build_accucities_london.py](../tools/earth/build_accucities_london.py) 使用本地模型库的 AccuCities Level 3 OBJ，在现有地球测试场景中保留 1 km² 城区的建筑、路网、桥梁和河道相对位置。道路、平地和河面进入一个有明确边界的地形工作区。桥面和挡墙保留源三角面与体素占用，便于保留地面上下的空间。工作区外缘过渡到台北新数据。本样板使用官方几何版 MTL 及按地表类别生成的颜色，资产署名和许可随场景交付。

```sh
export VSGRAYSIM_TAIPEI_DATA_ROOT=/home/mte/EarthData/Taipei80km
python3 tools/earth/build_accucities_london.py \
  --source models/Environment/AccuCitiesLondon/TQ3280_HD_SAMPLE_ZERO.obj \
  --data-root "$VSGRAYSIM_TAIPEI_DATA_ROOT" --out build/london-import
build/scene_package pack build/london-import/aerial.vtopic.json \
  build/london-import/accucities-london.vsimscene
build/gui/sim_earth_gui_tests --scene-topic-still \
  build/london-import/accucities-london.vsimscene build/london-import/aerial.png
```

## Vulkan 材质与阴影

局部体素地形在天气着色时接收当前视口的日月几何阴影。地形的深度比较按采样点估算接收面深度，减轻斜坡自阴影条纹。含偶数图块尺寸且全不透明的 PBR 图集提供一级对齐的缩小采样，保住原图块边界。图块尺寸随场景包保存，旧包可用已有 UV 恢复尺寸。

共享单一 UV 的纯色材质、平坦法线贴图和退化 UV 使用模型原有的顶点法线，避免在无法重建切线时产生随机黑点。具备有效 UV 和法线纹理的图块继续保留凹凸细节。离屏回归项 `voxel_atlas_normals` 同时核对这两种路径。

地球测试程序的 `--scene-topic-still` 可用 `VSGRAYSIM_REFERENCE_TERRAIN_LIGHTING=1` 和 `VSGRAYSIM_REFERENCE_SURFACE_FILTERING=1` 分别做阴影和纹理采样对照。`VSGRAYSIM_TERRAIN_SHADOW_DEBUG=1` 输出局部地形的几何阴影遮蔽。对照时使用同一场景包、相机和 UTC。

局部场景用米制坐标叠加地表分层。颜色和坡度用于推定岩土、植被、铺装及水面衰减权重。距离和像素覆盖范围共同衰减细节。原有影像、高程和天气仍参与渲染，微起伏只影响显示光照。

用 `VSGRAYSIM_SCENE_HDR=1` 打开地球场景的 HDR 视口。共用 Vulkan 核心在不透明通道结束后提供 RGBA16F 线性颜色、D32 反向 Z 深度和逐级取最近点的 R32 深度金字塔。玻璃在透明通道读取不透明颜色和深度快照，用预乘 Alpha 在线性 HDR 场景颜色中合成。Qt 交换链和 B/S 离屏输出共用这些通道与曝光、色调映射，视口调整尺寸后随附件换版更新玻璃绑定。

运动通道为静态表面使用相机变换，为刚体和可独立运动的体素部件使用相邻两帧的姿态。运动纹理存放上一帧 UV 减当前 UV、重投影反向 Z 深度和有效位。时域通道用历史深度拒绝新显露的表面，并依据可见透明覆盖和几何版本局部拒绝历史。相机跳切、时间回跳和窗口尺寸变化后重新建立历史。`VSGRAYSIM_REFERENCE_TERRAIN_LAYERS=1` 和 `VSGRAYSIM_REFERENCE_SCENE_TAA=1` 可分别对照地表分层和时域抗锯齿。

`sim_earth_gui_tests --scene-frame-resources TOPIC OUTPUT_DIRECTORY SUBJECT` 读回场景通道并输出 PNG、线性 PFM 和计时 JSON。第三个参数使用旋翼对象 ID 或可断裂的测试柱 ID，使用 `-` 时验证透明覆盖。设置 `VSGRAYSIM_BENCHMARK_FENCES=1` 采集各通道 GPU 计时，设置 `QT_QPA_PLATFORM=offscreen VSGRAYSIM_OFFSCREEN_FLIGHT=1` 选择离屏路径。

`sim_earth_gui_tests --scene-render-flight SCENE OUTPUT_DIRECTORY` 输出台北建筑样板的 72 帧固定航线与计时。使用 `VSGRAYSIM_BENCHMARK_FENCES=1` 同时采集稳定帧和含读回耗时。使用 `QT_QPA_PLATFORM=offscreen VSGRAYSIM_OFFSCREEN_FLIGHT=1` 在相同机位测试离屏输出。

## 共用 HDR 天空光

天空穹顶和环境捕获使用同一份大气散射查找表，按仿真 UTC 与天气求值。天空捕获将大气和体积云合成到 128 × 64 的线性浮点半球图。太阳和月亮的直射光从各自通道计算，捕获只积分天空和云的辐亮度。捕获完毕后，Vulkan 计算通道生成一个漫射层、五个 GGX 粗糙度反射层和一个镜面 BRDF 积分层。着色时在粗糙度层之间插值。

这份天空光供地形、PBR 目标、海面和船体材质采样。地形与目标沿法线取漫射光，海面和光滑材质沿反射方向采样。捕获随观察区域更新，小幅天气变化按约 0.25 仿真秒的周期合并，明显变化立即刷新。同一帧的各着色通道共享资源。全球远处海面继续用其所在地的日月方向，避免把近处晴空反射延伸到另一个经纬度的夜面。

体素云在共用 Vulkan 环境通道生成 128 × 128 的区域透光图，覆盖 32 × 32 km。地形、局部海面、船体水面材质及区域地球海面在各自位置沿日月光线取样。超出图幅或接近云底时与各自的旧求值路径平滑混合。相机位置和仿真天气决定刷新，窗口缩放沿用同一张图。`VSGRAYSIM_CAPTURE_SURFACE_CLOUD_SHADOW=1` 配合 `--scene-environment-resources` 读回透光图并检查窗口缩放前后的一致性。`VSGRAYSIM_REFERENCE_SURFACE_CLOUD_SHADOW=1` 恢复旧路径。

近海与区域地球海面从同一吸收和散射系数估算深水离水辐亮度，使用共用 HDR 天空和受云遮蔽的日月光。水面倒影与离水辐亮度按菲涅耳项分配，局部海面的倒影宽度及直射高光使用同一波面粗糙度。中尺度风浪提供连续的显示法线，像素无法分辨时将坡度能量计入粗糙度。后向散射占比为显示估算，台北场景未提供实测水体光学参数。`VSGRAYSIM_REFERENCE_MARINE_RADIANCE=1` 和 `VSGRAYSIM_REFERENCE_MARINE_SKY_LOBE=1` 分别用于对照深水散射和近海倒影。

`sim_earth_gui_tests --scene-sky-lighting-capture TOPIC OUTPUT_DIRECTORY` 固定机位和曝光，输出晴天、阴天、日落、夜间画面及 `lighting.json`。该模式读回原始天空图和 GPU 漫射层，按投影立体角独立核算天顶漫射辐照度。用 `VSGRAYSIM_REFERENCE_SKY_LIGHTING=1` 生成旧光照对照。报告中的刷新帧是包括天空更新在内的整帧渲染耗时。

## 近景阴影与局部间接光

共用视口为太阳和月亮保留近景级联，第一处分界约在 72 m。阴影投影对齐世界空间 texel，近景级联沿光向保留视锥外的投影物。地形与体素 PBR 目标按同一接收面深度采样，根据遮挡物距离和日月角半径计算半影。用 `VSGRAYSIM_REFERENCE_DIRECT_SHADOWS=1` 对照旧阴影。

陆地近景使用间距 5 m 的 9 × 5 × 9 米制探针阵列。后台在相机焦点周围用少量视线定位可见表面，分批在只读体素快照上查询遮挡和材质。每个探针沿 24 个方向查询 20 m 内的表面。Vulkan 按方向天空辐亮度和余弦权重估算 RGB 天空可见度，并独立计算六向一次反弹。一次反弹在命中面将直射辐照度换算为漫射辐亮度。地形和 PBR 目标按接收面朝向在空气侧插值，剔除固体内部和接收面背后的探针。地形列、目标形状和位置变化时重查受影响的探针，范围边缘渐变回全局天空光。远景和海洋场景使用天空光。用 `VSGRAYSIM_REFERENCE_INDIRECT_LIGHTING=1` 对照仅使用全局天空光的着色。

`sim_earth_gui_tests --scene-local-lighting-capture TOPIC OUTPUT_DIRECTORY` 输出相同 UTC 和镜头的正午、低太阳角移动序列及毁伤截图。报告分别记录稳定渲染 P95、阴影 texel 覆盖、间接光 GPU 读回和毁伤探针失效数量。用 `QT_QPA_PLATFORM=offscreen VSGRAYSIM_OFFSCREEN_FLIGHT=1` 验证离屏帧输出。

## 局部 HDR 反射

每个陆地近景视口维护一个 96 × 48 的世界空间探针。后台分四批查询同一份场景快照中的体素表面和材质，采样距离为 52 m。只有捕获位置、附近几何、材质或遮挡方向有明显变化时才重新查询。Vulkan 用共用日月与天空光计算可见表面的辐亮度，再生成五级 GGX 粗糙度过滤。天气变化可在原几何采样上重新打光。

目标 PBR 和湿地表使用同一反射图。着色时用探针范围与命中距离近似修正倒影视差，按粗糙度取样，探针边缘与未命中的方向渐变到天空反射。探针近似局部一次反射。窗口和离屏视口均支持 `VSGRAYSIM_REFERENCE_LOCAL_REFLECTION=1` 进行前后对照。

`sim_earth_gui_tests --scene-local-reflection-capture TOPIC OUTPUT_DIRECTORY` 按固定 UTC 拍摄晴天、阴天、湿地面和一圈环绕画面。若场景含 `reflection-wall`，还会移动它并核对反射读回。报告分别记录稳定帧和反射刷新帧耗时。

## 天气首帧与固定机位稳定性

有现成天空捕获且大幅切换天气时，先绘制云形预览，再分帧生成缓存和刷新天空反射。新云光照先用 6³ 的单云网格，随后每帧细化最多 8 朵云，恢复 24³ 网格。云底下方可临时降低体积云原始采样分辨率，稳定后恢复原分辨率。小于光照网格空间尺度的风致位移可复用近期光照，单云密度和仿真天气继续按时间更新。

HDR 抗锯齿将有亚像素偏移的光栅帧重建到固定输出坐标。相机、仿真时刻和场景版本连续稳定后停止改变光栅偏移。视角、天气和光照不动时，体积云可复用已收敛的重投影结果。

地球测试程序可设置 `VSGRAYSIM_WEATHER_PROFILE=1` 保留 GPU 分段记录和首帧计时，设置 `VSGRAYSIM_WEATHER_STABILITY_FRAMES=1` 额外保存固定机位序列。天气调度及 HDR 输出坐标可分别用 `VSGRAYSIM_REFERENCE_WEATHER_TRANSITION=1` 和 `VSGRAYSIM_REFERENCE_SCENE_RESOLVE=1` 对照。

## 目标材质视图与 Cycles 对照

Qt 场景设计器的「工具 → 三维目标材质视图」可以切换地球场景中 PBR 目标的完整光照及独立通道。材质调试时停用 HDR 色调映射及画面时域累积。着色法线、几何法线和切线使用相机空间向量，编码为 `0.5 + 0.5 × XYZ`。太阳漫反射诊断显示单位太阳方向下的余弦响应及漫反射颜色，完整光照视图同时包含各自的阴影和环境贡献。

| 通道 | 导入和渲染约定 |
| --- | --- |
| 基础色 | 颜色贴图默认按 sRGB 解码，在线性空间与颜色因子相乘，图集按 sRGB 写入与采样。OpenUSD 可以显式声明线性输入。 |
| 着色法线和切线 | RGB 法线贴图使用线性数据。法线扰动在切线空间求值并重投影到图集的 UV 基底。法线贴图缩放、切线朝向和镜像手性参与烘焙。 |
| 粗糙度和金属度 | 线性标量，图集 G 是感知粗糙度，B 是金属度。GGX 使用感知粗糙度的平方。 |
| 环境遮蔽 | 图集 R 是线性间接光衰减系数。 |
| 自发光 | 颜色贴图按来源声明解码，在线性空间乘以自发光因子。大于 1 的自发光资产使用每像素 4 字节的 `RGB9E5` 图集，分量上限为 65,408。旧资产可继续使用 0–1 的线性 8 位图集。 |

glTF 的 `KHR_materials_emissive_strength` 和 OpenUSD `UsdPreviewSurface` 的线性 `emissiveColor` 会进入同一烘焙路径。Vulkan 的局部漫射和镜面探针使用同一份线性自发光数据，显示阶段再统一做 HDR 曝光和色调映射。数值采用引擎线性光度单位。glTF 的标量透射率用于薄玻璃的菲涅耳反射和透射合成。湿地表按湿润程度增加介电反射层，水膜粗糙度由湿润度和地表微结构控制。

新导入的大块共面立面按所属体素建立等距图集采样网格，相邻面片沿用连续的源 UV，过窄的面片保留原来的紧凑采样。已有工程包中的图集可继续读取。重新导入原模型并发布后，已归档资产也可使用新的采样网格。占用、碰撞和传感器的物理材质沿用原有数据。可见光成像继续从同一基础色图集取样。

```sh
VSGRAYSIM_SCENE_HDR=1 QT_QPA_PLATFORM=offscreen VSGRAYSIM_OFFSCREEN_FLIGHT=1 \
  build/gui/sim_earth_gui_tests --scene-material-capture TOPIC OUTPUT_DIRECTORY BUILDING_ID
blender --background --factory-startup --python-exit-code 1 \
  --python tools/earth/compare_cycles_material.py -- OUTPUT_DIRECTORY
```

`reference.json` 记录已提交的表面三角形、UV、相机和太阳方向。Cycles 用这份几何及相同贴图逐层渲染。完整光照对照中，Cycles 以导出的太阳光和简化环境光照亮单个资产。使用 `VSGRAYSIM_REFERENCE_FACADE_ATLAS=1` 在重新导入时恢复逐片烘焙，以便在相同场景下对比接缝。

### 完整光照逐层对照

同一菜单支持太阳直射、太阳阴影可见率、天空漫射、局部间接漫射、环境镜面反射、其他灯光及线性合成光照。太阳直射包含太阳的漫反射和高光，已经乘上云层透射率及几何可见率。天空漫射包含局部探针可见率，无遮挡天空漫射单独采样天空积分，可用于定位探针导致的明暗变化。环境镜面层包含天空和局部探针反射。直射、天空漫射、局部漫射、镜面、其他灯光与自发光应能在线性空间重合成完整光照。

玻璃的高光沿用直接光和环境镜面各自的菲涅耳项，漫反射使用剩余的非透射份额。斜视时，环境镜面使用受几何面约束的反射方向，并按 GGX 波瓣在表面可见一侧的比例衰减。glTF 薄片按基础色调制透射，采样同像素的背景。材质视图提供玻璃反射、透射、吸收比例和采样背景。用 `compare_cycles_material.py` 的 `--transmission-calibration` 选项增加不透明背景和单位亮度对照。单位亮度对照会校正 Cycles 在单层几何上使用的界面色调。

已知厚度的平行玻璃可在场景对象上声明 `"glass_slab": {"thickness_m": 0.08, "attenuation_distance_m": 0.20, "attenuation_color": [0.70, 0.85, 0.95]}`。透射率沿用导入的 glTF 材质，折射率取 1.5，RGB 吸收按玻璃内实际行程计算。透明通道沿出射光线在不透明深度快照中逐像素查找首个有效背景，跳过玻璃前方的深度。屏外或超出步进范围时回退到原像素。省略厚度参数时使用薄片路径。

湿地反射与厚玻璃折射共用 `scene_depth_trace.glsl`。查询按反向 Z 深度金字塔的实际分块跳过空区及位于整段射线后方的区域，在原分辨率核对首个深度命中。湿地反射在透明绘制前解析，可见命中用屏幕辐亮度取代原环境反射分量。未命中时沿用天空与局部探针。反射后的不透明颜色重新发布给玻璃、运动和时域通道。用 `VSGRAYSIM_REFERENCE_DEPTH_TRACE=1` 对比逐像素查询，用 `VSGRAYSIM_REFERENCE_SCREEN_REFLECTION=1` 对比环境探针路径。帧资源报告独立记录屏幕反射和透明通道的 GPU 时间。

```sh
VSGRAYSIM_SCENE_HDR=1 QT_QPA_PLATFORM=offscreen VSGRAYSIM_OFFSCREEN_FLIGHT=1 \
  build/gui/sim_earth_gui_tests --scene-lighting-parity TOPIC OUTPUT_DIRECTORY BUILDING_ID
blender --background --factory-startup --python-exit-code 1 \
  --python tools/earth/compare_cycles_material.py -- OUTPUT_DIRECTORY
python3 tools/earth/analyze_lighting_capture.py OUTPUT_DIRECTORY
```

验收固定 UTC、相机及天气，加载同一场景的局部地面、建筑和植被。两端都使用这些参与光照的局部几何，保留同一套天空输入，停用月光。Vulkan 从 HDR 附件读出各层 PFM 和实际天空半球辐亮度及不透明度。Cycles 将该半球按场景方向重采样到 HDR 环境，分别用太阳和天空渲染。参考端将放射度通道按材质颜色相乘，提取太阳直射、天空直达漫射、间接漫射和环境镜面。几何阴影由白色漫反射和单位太阳得到，使用同一太阳方向的无遮挡余弦响应换算成可见率。

### 材质页的多通道发布与降级

基础色、法线、粗糙度金属度和自发光使用同一材质的页组。基础色在线性光中求平均后编码为 sRGB。法线 mip 重新归一化，粗糙度在 GGX 参数的平方域合并原始粗糙度与法线方差。遮挡和金属度保持线性。HDR 自发光先解码为线性辐亮度，再对采样范围求平均并写回 RGB9E5。图集的对齐方式限制 mip 深度。含透射标签或非不透明 alpha 的材质固定使用源级别，保护玻璃和裁切边缘。

四个通道分别缓存图像，整组预留细节页预算并提交一次上传。完整的新描述符在帧边界切换，旧绑定随提交帧的 GPU 栅栏回收。视口继续使用完整的低级别材质，直到整组细节页都可用。只编辑贴图或材质参数时，场景可以复用几何页。

`--scene-texture-pages` 可检查同设备复用、编辑和回收。使用 `VSGRAYSIM_TEST_MATERIAL_PAGES=1` 选用含四通道的校准资产，配合 `VSGRAYSIM_TEST_STREAMED_TEXTURE_EDIT=1` 检查远近切换和帧内通道一致性。Cycles 的材质通道使用现有对照脚本的 `--material-only` 选项。玻璃的 Cycles 总光照包含独立的透射通道。

报告在相机投影一致的建筑内部像素上统计误差，保留探针状态、线性叠加误差和阴影覆盖。并排图对两端采用相同曝光和色调映射曲线。主对照以体素材质着色为观察对象。地面与相邻物体提供共同的遮挡和反弹几何。

共享 PBR 目标的直射漫反射使用归一化 Lambert 项，感知粗糙度用于 GGX 镜面项。可用 `VSGRAYSIM_REFERENCE_DIRECT_ENERGY=1` 恢复旧直射响应并拍摄对照。分析脚本可接受 `--max-direct-relative-error 0.08`，检查当前样例中两端共同无遮挡像素的平均直射能量。后续修复顺序和验收条件见[地球场景渲染修复计划](render_quality_roadmap.md)。

## Vulkan 分簇显示

场景主题的 `earth` 对象支持 `"clustered_rendering": true` 和可选的 `"cluster_error_pixels": 0.65`。也可通过环境变量 `VSGRAYSIM_CLUSTERED_RENDERING=1` 为该进程启用，主题中的显式设置优先。误差阈值用屏幕像素表示，设为 0 时只裁剪视锥外的簇。Vulkan 显示队列须支持计算。海洋场景沿用原绘制路径。

显示缓存从体素快照构建。按对象 ID 和不可变表面版本找出变化的绘制节点，只编译新增或变化的节点和计算批次。已有纹理通道按尺寸、采样设置和内容复用。可见性计算先裁剪每组最多四个叶簇的父簇，再检查叶簇并压紧索引。地形叶簇保留共享边界顶点，根据屏幕误差从精、中、粗三套索引里选择可用级别。带纹理的模型簇使用原始三角形及材质。碰撞、传感器和工程包继续读取原始体素快照。

启用 `terrain_display_paging` 后，局部地形按 4 × 4 划分显示页。先用 256 × 256 低分辨率底图显示，再按可见范围、屏幕占比和容量预算补细纹理页。后台准备裁剪数据，渲染每帧最多补一张细纹理页。纹理裁剪附带边缘像素，并沿用地表 UV。编辑或毁伤时，三角顶点、法线和 UV 均相同的几何页可复用，纹理页按源图复用。陆地场景中的同源、同材质、同几何刚性静态结构可合并为实例批次，各对象保留独立 ID 和仿真状态。目标纹理以现有图集通道为复用单位。

地球测试程序可用同一场景包拍摄、读回 GPU 绘制命令，并核对新增、毁伤和场景重开。`--scene-city-orbit TOPIC OUTPUT_DIRECTORY` 用相同 UTC 测量城市、轨道及返回后的渲染读回、整帧耗时和页面驻留。对照时可用 `VSGRAYSIM_REFERENCE_TERRAIN_STREAMING=1` 与 `VSGRAYSIM_REFERENCE_STATIC_INSTANCING=1` 分别关闭两项优化。纹理页报告统计局部底图与纹理页的基础层字节数，整卡显存还包括分配对齐、各级 mip、全局地球和其他渲染资源。

```sh
build/gui/sim_earth_gui_tests --scene-cluster-capture \
  build/taipei-street/rebuilt/nangang-street.vsimscene \
  build/taipei-street/rebuilt/inspection.json build/taipei-street/cluster-capture
```

### 将航测区与外围地球影像连续显示

地区配方里的正射影像通常覆盖到精细建模边界以外。以下命令把这部分实测影像烘焙成可选的地球显示瓦片，凯库拉漫游配置的 `earth_map` 引用生成的地图。重建所需的 Python 环境与地区地形生成工具相同。

```bash
python3 tools/earth/build_survey_imagery_context.py \
  --region config/earth/kaikoura-terrain-region.json \
  --source-root models/Terrain/Regions/kaikoura/sources \
  --base-map models/Terrain/Regions/kaikoura/earth/coastal-video.map.json \
  --output models/Terrain/Regions/kaikoura/earth/survey-context \
  --map config/earth/kaikoura-survey-context.map.json
```

换地区时指定该地区的配方、原始正射影像目录和已发布的地球 TMS 地图。工具会读取有效测绘覆盖，按 1.5 m 左右的显示采样重投影，在覆盖边缘和图幅外沿以线性光混合到原影像。凯库拉外圈宽度默认 600 m，可用 `--collar-m` 调整。瓦片分辨率取决于地球 LOD 和纬度，模型内圈仍从原始近景影像分级流送。输出清单记录源图、有效面积、采样间距和各级瓦片数。原生地球先选定原 DEM 与有效父级，再应用可用的 512 像素照片页，缺页时直接使用原地图。

连续漫游和原航线采集共用异步颜色页调度。单帧颜色页变更量见 `imagery-rebound-color-bytes`，等待清晰页数见 `imagery-pending-pages`。全帧 GPU 上传还包括几何、材质和地球页。较大的单张颜色页允许独占一次发布机会。
