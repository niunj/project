# 地表与植被运行时

## 资产与物理边界

凯库拉入口为 `models/Terrain/Regions/kaikoura/semantic/roam.json`。相机在该入口声明的局部米制坐标中移动。影像、高程、占用与覆盖图保持原样。表面纹理、草叶和灌丛外壳只供显示，不能据此增加物理碰撞、遮挡或多光谱材质精度。

地表影像清单可以指定 `surface_detail_path`，路径相对于清单。新版 `tools/earth/refresh_terrain_ground.py` 在发布时自动加入共用图集。已发布的本机区域包属于 Git 忽略目录，分发时需一并提供该包和 `models/Terrain/Materials/surface-v1.png`。旧清单未指定图集时保留程序化材质。区域的植被高度图和墙面、铺装净距图仍是植被分布依据，图集不负责识别地物。

## CPU 处理

- TerrainRuntime 在解码工作线程对高分辨率彩色页做限幅亮度细节恢复。线性材质预览页按均方根缩减粗糙度，净距页按最近障碍缩减。颜色缓存由同场景的多个视口共享。
- VegetationRuntime 生成四级嵌套根点和独立的灌丛外层枝叶模板。SceneRuntime 负责构造可复用几何页和视口绘制列表。草簇分别在 7、14、23 米切换，叶片先收窄再退出。远景保留同根的三叶骨架，包含两片弯曲叶。草冠在 44 至 80 米间逐渐降低，最后一层单叶在 33 至 57 米间淡出，灌丛外层到 48 米，灌丛主体到 72 米。距离为视点到扩展分块包围盒的最短距离，着色器另外按根点距离渐隐。
- 两个 CPU 库均可直接使用 CMake 以各自源码目录独立配置、构建并运行 CTest，接口不依赖窗口或 Vulkan 设备。SDK 使用已有的世界、相机和渲染接口。

## GPU 显示

- 同一视口共享一份线性纹理图集。当地表为第 4 版材质、第四纹理槽空闲、基础色预算至少 64 MiB 且投影达到 256 像素时，发布临时第 5 版绘制材质。第四槽存放微表面，不参与自发光。原有自发光槽已使用的对象保留原材质。图集不计入基础色的预算，原始 RGBA 独占约 18.1 MiB，另计 mip。
- 图集四象限依次为岩壁、泥土、沥青和混凝土。每个象限有 1024 像素有效宽度与两侧各 32 像素循环边带。通道依次为去除大范围颜色的亮度残差、切线法线 U/V、粗糙度。原图来源、署名和摘要随图集保存在同名 JSON 中，重建方式见 `tools/earth/bake_surface_detail.cpp`。这部分是通用材质样本，不是凯库拉局部实测。
- 岩面按朝向混合三向投影，地表用屏幕足迹控制颗粒和法线衰减。草冠采样原来的叶片纹理及其高度通道。灌丛外层和主体从同一覆盖场求得冠高。当前帧与前一帧各用自己的风相位，分开计算运动矢量。

## 复核画面

在仓库根目录执行以下命令。可省略 `--baseline` 只看当前版本。需要 FFmpeg 和可用的 Vulkan 设备。

```sh
python3 tools/earth/review_ground_cover.py \
  build/no-vsg-product/lib/rendering/vsgraysim_native_view \
  build/ground-review --baseline /path/to/previous/vsgraysim_native_view
```

左右两侧各为 1280×720。固定日期为 2026 年 12 月 8 日，曝光倍率 1。日间使用 UTC 00:00，傍晚使用 UTC 06:42，傍晚和风动镜头为 8 m/s。检查贴地草叶有无孤立黑线、灌丛轮廓是否断成块、岩面有无网格和接缝、铺装标线是否保留。固定机位风动片不能代替漫游时跨级切换的验收。

## 观测树冠、近景灌丛与碎石

影像清单的可选字段 `tree_observations_path` 相对于清单定位。发布脚本检查区域包中 `detail/trees/trees.json` 的锚点，运行时再核对场景锚点、标识唯一性、根点、树高和冠幅。只读 `observations`，不重复导入旧的树冠模型。凯库拉原树冠目录包含 144 条 LiDAR 树冠提取记录，覆盖局部 X 从 −600 到 400 米、Z 从 −400 到 600 米。具体树种、树干中心、枝条、叶片和碎石位置均是重建或推定值。分发数据包时须带上该目录及原始来源和许可记录。

- VegetationRuntime 根据稳定种子生成锥形树干、分叉、末梢和带折线叶脉的叶片。TerrainStream 按冠底分档、株形、近远级别共享几何，用观测尺寸和位置实例化。近处灌丛由覆盖高度、连续覆盖面积和建筑、铺装净距选点。只在显示副本上抑制与观测冠幅重叠的灌丛，远处回到覆盖层。缺少观测的区域不补造大树。
- TerrainRuntime 按世界坐标 4 米网格生成碎石候选点。TerrainStream 仅对近景第 4 版地表按净距、植被、材质孔隙率与坡度过滤，按当前地表绘制页的三角形重心坐标贴合坡面。更换地形页、变换或跨网格时重建。几何只用于显示，不写入物理占用或传感器场。
- 当前与上一时刻的风相位分别驱动顶点与运动矢量。主绘制和阴影页共享枝叶变形，根部固定，叶端附加高频摆动。叶背包含直射透射、树冠内近似散射和天空半球透射。屏幕空间使用短距离太阳方向深度查询补直接阴影，邻域地平线仅衰减间接漫射。视口外和被遮挡的接触细节受限于可见深度和常规阴影页。
- 复核脚本可选 `--shots grove leaf shrubs chips gust`。其中 leaf 和 chips 在 UTC 05:48 采集，backlight 在 UTC 06:42，gust 是 8 m/s、24 帧每秒、4 秒的固定机位。帧率是编码时间轴。左右对照共用同一清单和 UTC，旧程序忽略新增的树冠字段。

## 树种、叶背与林下覆盖

- `VegetationRuntime/Species` 使用可复用的树形预设。树冠观测可选填 `species`，允许 willow、eucalyptus、pine、broadleaf、scrub。缺省按高冠比、冠底比例和稳定 ID 选择近似外观。未知标签会拒绝加载，便于发现配置错误。凯库拉的树冠观测没有逐株树种标注。合并两份目录后共有 882 个普通阔叶型、1,242 个宽冠型、204 个高干型和 135 个松型，均为视觉推定。另有从覆盖图生成的灌丛。
- 主干下部用连续环带构成，根颈的分布、弯曲和收尖随种子变化。叶片与树皮使用各自的局部坐标。当前版松型使用成束的窄叶近似针叶。根系是局部树形的一部分，不是地下根网或 LiDAR 还原的实测根系。地表坡度很大时仍需专门检查根颈贴合。
- 区域影像清单可选 `woodland_path`。发布脚本会加入 `models/Terrain/Materials/woodland.json`。与清单一起分发相邻的两张 PNG。没有图集时保留程序材质，禁用依赖图集的林下层。显卡使用 sRGB 基色和线性法线 XY、粗糙度、相对透射近似。叶片透光按树形、叶脉、材质和当前照明组合，不向仿真层提供光谱测量值。
- 归档包含 Poly Haven 的 CC0 材质来源、作者和输入摘要。下载清单中每个 inputs 的 url，并按 file 命名放入同一个目录。在项目根目录用以下命令重建材质。原始叶片只有两组通用样本，不能据此外推本地物种。

```sh
c++ -std=c++20 -O2 -Ithird_party/assimp/contrib/stb -Ithird_party/openusd/pxr/imaging/hio/stb tools/earth/bake_woodland.cpp -o /tmp/bake_woodland
/tmp/bake_woodland /path/to/verified-inputs models/Terrain/Materials
```

- 林下层由树冠的稳定种子决定候选位置，TerrainStream 按当前地表支撑、坡度、材质和净距过滤。在近地相机周围复用地表分块缓存。枯枝、落叶和小型地被植物单独绘制，腐殖层按世界米制坐标采样，使用透明渐隐边缘。植被几何只参与显示。遮挡、碰撞和多光谱查询仍使用原物理数据。
- 使用 `--shots root trunk crown grove coastal pine leaf gust` 复核根颈、树干、近叶、树形、逆光和风动。每个机位固定曝光和 UTC，前后对照需使用不同构建的原生程序。不能将画质对照解读为 UE 同场景复现或性能结论。

## 近景实物枝叶资产与树冠散射

`models/Terrain/Materials/woodland.json` 中可选的 `nearTrees` 按外观类型注册模型。与清单一起分发 `trees/` 下的 TR01 几何页和 PNG。没有注册的类型沿用生长模型。凯库拉的阔叶型、宽冠柳型、松型分别使用 Poly Haven 的 Tree Small 02、Island Tree 02、Pine Tree 01。宽冠外形匹配不代表鉴定为柳树。高干型暂用阔叶资产按观测高宽比适配。近景灌木使用 Shrub 02。测绘只提供位置、高度和冠幅等约束，不提供枝叶细节。

- 资产烘焙保留原有树皮、枝条和针束的独立 UV，包括指定第二 UV 集及 KHR_texture_transform 的材质。枝叶使用 2K 覆盖率、颜色、法线和粗糙度输入。基色在**线性域**乘覆盖率后编码为 sRGB，采样 mip 后解预乘。覆盖率测试与实心阴影使用相同纹理、偏置和阈值。树干与主枝不按透明叶片处理。
- 在原始叶片上分片求三角形面积，累积到 48³ 局部场，按六个轴向的光学厚度估算漫射天空可见率。用顶点法线的长度存这个量，方向在法线变换后归一化。该场是静态近似，不含周围其他树对漫射天空的遮挡。动态直射由阴影页控制。叶片背面透射、三阶局部漫反射近似、天空光回填共用当前太阳、天气与积雪参数。未实测叶片光谱，也没有进行路径追踪校准。
- 相机到树冠中心的距离达到树高的 1.7 倍时开始过渡，起点限制在 8 至 25 米，至起点距离的 1.8 倍时完全使用分层资产。资产首次进入范围后解码，视口副本共享。每个树位下各部件共用观测 ID 和风场，运动历史另按几何键区分。冠底调节幅度不超过树高的 12%。细节树出现时，方向光阴影分区切到 16、192、2400、24000 米，物理页池不扩容。渲染细节不会生成新碰撞体或传感器目标。

### 重建与验证

原始来源、许可和作者见 `woodland.json`。将 `trees/sources.json` 中 inputs 各条目的 url 按 file 保存到同一输入目录并核对摘要。松树仅用第一个变体，清单另外记录了本次读取的两个二进制区间及其 SHA-256。支持用完整原始 bin 烘焙。以下命令在项目根目录执行，需 Python、NumPy、SciPy 和 C++ 工具链。

```sh
out=models/Terrain/Materials/trees
c++ -O3 -std=c++17 -shared -fPIC third_party/support/meshoptimizer/{allocator,simplifier}.cpp -o /tmp/trees-meshopt.so
python3 tools/earth/bake_tree_parts.py "$INPUT" /tmp/trees-meshopt.so "$out"
c++ -std=c++20 -O2 -Ithird_party/assimp/contrib/stb -Ithird_party/openusd/pxr/imaging/hio/stb tools/earth/bake_tree_maps.cpp -o /tmp/bake_tree_maps
/tmp/bake_tree_maps "$INPUT" "$out"
python3 tools/earth/review_ground_cover.py "$VIEWER" "$OUTPUT" --baseline "$PREVIOUS" --shots crown pineTip leafTip floor dapple leaf gust
```

TR01 是显示资源，全部字段使用小端序。头部为四字节标识、32 位顶点数和 32 位索引数。随后每顶点为八个有符号 16 位值。位置和带可见率的法线各三个分量，量化比例 30000，UV 两个分量，量化比例 4096。末尾为 32 位三角形索引。运行时只从烘焙页读取，不依赖联网、建模工具或源 glTF。

## 连续林带与草甸

- 原始 144 个树位和 ID 保持不变。补充目录 `detail/trees/display-crowns.json` 由同区分类点云重新分冠，去重并筛掉不满足道路和建筑净距的候选，增加 2,319 个显示树冠。影像清单通过 `display_crowns_path` 引用它。旧场景省略此字段时仍可用。两份目录同锚点，禁止 ID 重复。显示覆盖只限有测绘支持的区域。树位、树种和草丛均不是逐株实地调查结果。
- 邻冠的宽度、距离和相对高度控制遮蔽与下层覆盖。松型补充一组反向收缩的枝条和针束。远景将同一套几何和颜色烘焙到三个正交方向，每方向五层，中央层容纳主干。主绘制与阴影分别使用互补阈值交接，改变风或混合权重会使对应阴影缓存失效。切片是近似表示，斜视时细枝轮廓和通光量仍有差异。
- 草地沿用树木的 TR01 格式、基色覆盖率、法线、粗糙度、透光、风与阴影。两种高草与匍匐草组成近景，林缘按冠下遮蔽加入蕨丛。2 米单元按世界坐标播种，覆盖率、株高、坡度与铺装净距决定存活。外围一圈图素仅供高程插值。高草和密草在 3.8 至 6.4 米淡出，另一层低草和稀疏细草丝在 5 至 14 米淡出，再由已有草叶与草冠材质维持覆盖。灌木在 24 至 38 米淡出。近景页按视口缓存，离开后释放，源资产跨视口共享。
- 重建时从 `models/Terrain/Materials/flora/sources.json` 取各资产的 inputs，按 file 命名存到同一个目录并校验 SHA-256。五份 Poly Haven CC0 资产包含 Shrub 02、Fern 02、Grass Medium 01、Grass Medium 02 和 Grass Bermuda 01。保留原有树木资产及上节编译的贴图工具。以下命令在仓库根目录运行。区域目录按原约定独立分发，重新发布地表时保留两个树冠目录。

```sh
c++ -std=c++20 -O3 -Iinclude -Ithird_party/assimp/contrib/stb -Ithird_party/openusd/pxr/imaging/hio/stb \
  tools/earth/bake_crown_slices.cpp lib/vegetation_runtime/TreePart.cpp -o /tmp/crown_slices
python3 tools/earth/bake_ground_flora.py "$FLORA_INPUT" models/Terrain/Materials /tmp/bake_tree_maps /tmp/crown_slices
K=models/Terrain/Regions/kaikoura
python3 tools/earth/forest_observations.py "$K/semantic/natural-ground/terrain-imagery-tiers.json" \
  "$K/sources/kaD2193/BT27_10000_0505.tiff" "$K/survey/terrain-ellipsoid.tif" \
  "$K"/{detail/sources,sources/kaikoura-lidar-2022}/*.laz
python3 tools/earth/review_ground_cover.py "$VIEWER" "$OUTPUT" \
  --shots bladesPull meadowPull forestPull pinePull grovePull
```

每段 144 帧，24 帧每秒，风速 8 米每秒，固定 2026-12-08 UTC 00:00、晴天、曝光倍率 1。这里的帧率是视频播放速率。复核旧版本时使用配套的旧影像清单和树库，避免让旧程序读取新增的资产类型。

### 细草丝与阵风

`VegetationRuntime/GrassBlade` 只定义静止时的几何和分布。根据地表坐标、坡度、树冠透光和已有草高，计算相邻草簇共享的倒伏方向、枯草比例和弯曲程度。每株细草沿单位切向等弧长采样八段，叶片向末端收尖，宽度沿叶长变化。叶龄和倒伏是确定性的视觉变化，不代表测得的物种、含水率或风灾记录。基础草叶网格在最近一级也增加到五段。

`TerrainStream/Meadow` 在近景单元中混合低矮匍匐草、带纹理的高草和细草丝。细草页使用显示层 Wood 分支的 -7 标识，法线通道存储根部到截面中心的向量，UV 存储叶面两侧、枯黄程度和归一化弧长。主绘制、阴影与上一帧投影共用同一变形。着色器按风向采样大尺度风带、次级扰动和叶端颤动，绕固定根部旋转草丝。叶龄增加时弯曲响应减小。距离变远时按每片叶子的稳定偏移逐渐收回草冠，避免在细叶上逐像素抖动剔除。显示页不写入体素占用、碰撞体或传感器场。

每丛近草有一层贴坡短叶。根部、低层草毡和测绘地表在近处混入共同的根色。草叶透射根据风中弯曲后的叶面计算，叶龄、叶高和入射角控制强度，直接受光部分受同一阴影约束。逆光静帧 grassRim 和带风镜头 rimWind 使用 06:42 UTC 和 8 m/s 风。

细叶按投影宽度估计像素覆盖率。内部运动缓冲的 w 分量用正负号和 2 加覆盖率临时编码，公开附件仍返回 0 或 1。合成时仅混入当前帧相邻、更靠后的近距离表面，跳过天空和前景。这个滤波只能处理已有光栅样本，不能恢复未命中像素中心的叶片。远处以连续起伏的草冠与受风地表着色接替单叶，共用世界坐标风场，底图不平移。超出草冠距离后保留受风明暗，单叶和草冠几何不再绘制。

凯库拉草地验收使用同版本资产。固定机位 wind、拉远终点 distantWind 与两条连续路线均为 8 m/s，blades 和 turf 静帧无风。以下两条命令分别导出带风对照视频与高分辨率静帧。每侧按指定分辨率独立渲染。

```sh
python3 tools/earth/review_ground_cover.py "$VIEWER" "$OUTPUT" --baseline "$PREVIOUS" --shots bladesPull wind meadowPull distantWind rimWind
python3 tools/earth/review_ground_cover.py "$VIEWER" "$OUTPUT/close" --baseline "$PREVIOUS" --resolution 2560 1440 --shots blades turf grassRim
```

### 分层植被与冠内光照

- VegetationRuntime 描述草地和灌丛的相对层高，SceneRuntime 在同一张可复用几何页内建立互不连面的层网格。三层草地与两层灌丛共用原有覆盖、支撑高度、净距和对象 ID。各层以同一世界坐标风场计算不同弯曲量，当前帧和上一帧分别投影。近处降低草毡以露出实叶，中远处由上层簇群补足轮廓。上层孔隙由固定在根部的两级密度场决定，影像不会随风滑动。
- 有实物灌丛素材时，按稳定种子选择外层，近处同根追加较矮的枝叶变体。有林下图集时再复用一套分叉枝条补内层，在 12 至 23 米逐渐收缩。每层使用同一灌丛的根点和选取 ID。叶簇、树种、分层高度和光学系数均为显示推定，不增加实测数据或体素碰撞。
- 地形加载时累计邻冠的方向与相对遮蔽。绘制时将天光开敞度和朝向太阳的空隙比例分别送入有贴图的木本叶片材质。光照随太阳方向变化，原始基色、贴图和几何版本不随光照重建。
- 自研 Vulkan 着色器在局部草柱和灌丛中沿入射方向取三个密度样本。在树木上计算从叶片到椭球树冠边缘的弦段，再积分带疏密变化的叶面积，针叶树增加上部收束。太阳直射按光学厚度衰减，并保留已有阴影页的遮挡。漫射回填采用各向同性、按颜色通道求和的多次散射近似，受截获的能量和开敞度限制。该模型不做逐片叶子的全路径追踪，树冠包络也不等同于实测三维消光场。
- 原生地球测试程序的复核命令如下。带风路线使用同一 UTC、曝光和风速，静帧另有无风与逆光机位。只检查画质与功能。

```sh
python3 tools/earth/review_ground_cover.py "$VIEWER" "$OUTPUT" --baseline "$PREVIOUS" \
  --shots turf grassRim scrub thicket grove forest stand spray meadowPull distantWind scrubPull grovePull forestPull pinePull
```

## P21 自然地表材质与树冠光程

- 清单的 `natural_detail_path` 与 `surface_detail_path` 配套，指向 `models/Terrain/Materials/natural-v1.png`。旧清单使用标准 `surface-v1.png` 时可自动发现同目录的自然地表图集。两者合并为一张 2176 × 4352 的线性显示纹理，沿用原有材质槽，两个视口共享页。只提供基础图集时继续支持 2176 × 2176。额外四张图约增加 18.06 MiB 未计 mip 的 RGBA8 驻留。使用显式路径时缺失或尺寸错误会报错。
- 资产清单 `natural-v1.json` 记录 Poly Haven 作者、来源、尺寸和输入 SHA-256。按其 inputs.file 保存三组输入通道，使用 `tools/earth/bake_surface_detail.cpp` 文件头的编译命令，再执行 `/tmp/pack <输入目录> models/Terrain/Materials/natural-v1.png --natural`。四种图的采样跨度分别为 1.30、2.51、3.00 和 3.15 米。保留影像底色，混合高频亮度、法线斜率和粗糙度。碎石比例、林地底色混合来自地表类别、坡度与明度估计。已生成的林下覆盖几何额外采样林地材质，无需单独上传。
- 树冠实体与远景层片使用同一旋转尺度。沿朝天和朝光的椭球弦分五段积分，滤掉小于像素足迹的空隙。体积光程与归一化光程混合，限制高树过暗。跨树遮挡仍使用林分光学数据。局部 GPU 探针提供林下天空遮蔽和反弹。上述变化均限于可见光显示。
