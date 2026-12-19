# 体素渲染能力与分模块验收

2026-12-10 的整景复核汇总了原生路径、兼容入口、台北独显实拍、各通道长帧与分批升级条件。[整景画质审查与升级设计](native_scene_quality_review.md)

目标是在同一套自研 Vulkan 体素渲染核心中，从轨道连续观察到局部地形和目标，同时渲染昼夜、大气、云与海洋。Qt 管理窗口和交换链，B/S 工作进程管理离屏输出与编码。两端的原生路径共用地球视图准备、场景快照、管线与帧图。仿真继续以体素占用、物理材质、断裂、刚体和碰撞为权威数据。UE 用于对照实时观感和大场景稳定性，Cycles 用于逐层核对材质和光照能量。[总体设计](voxel_render_engine_design.md) · [原生帧图](../lib/rendering/NativeVoxelRenderer.cpp) · [交付与验收门槛](voxel_render_engine_delivery_plan.md)

## 现有实现与画质缺口

| 模块 | 当前原生实现 | 达到高质量产品效果仍需补齐 |
| --- | --- | --- |
| **体素地球与地形** | 原生 WGS84 瓦片、相机裁剪、相邻层级过渡和局部覆盖切边。烘焙体素柱保留多个实心区间。局部地形按权威分块发布几何、LOD 和贴图。台北地表沿用影像和高程，增加随屏幕足迹衰减的法线及粗糙度细节，以及按坡度变化的湿地与积雪。 [地球瓦片](../lib/scene_runtime/NativeEarth.cpp) · [地形发布](../lib/scene_publication/NativeVoxelPublication.cpp) · [地表材质](../shaders/viewport/native_voxel_ground_material.glsl) | 地形要继续验证局部细区嵌入全球瓦片时的色差、接缝和多级视距抖动。近地真实感依赖精细高程、正射、建筑轮廓和高度、树木与道路数据。地表小尺度凹凸是渲染派生信息。地形分类仍含按影像色彩与坡度的推定。 |
| **体素目标与碎块** | 支持发布精细体素表面、基础色、切线空间法线、粗糙度、金属度、自发光、透明和有限厚度的玻璃。目视法线方差参与高光过滤。目标和碎块进入统一的原生不透明分簇和阴影调度，材料诊断可以单独导出。 [目标发布](../lib/scene_publication/NativeVoxelPublication.cpp) · [表面光照](../shaders/viewport/native_voxel_surface.glsl) | 贴图细节和损伤轮廓随资产及体素格距确定。应补可流送的大图集细粒度瓦片、薄件与透明层消失保护、复杂材质完整导入，以及毁伤前后原模、体素显示和权威碰撞的同机位对照。 |
| **线性 HDR 光照** | 四级太阳虚拟阴影，每页有效深度 128 × 128，按需求在 400 个物理页中驻留。脏页重绘，GPU 完成后提交缓存映射。屏幕内使用反向深度金字塔，屏幕外用两级空间探针补足间接光和反射。原生不透明时域合成按对象、深度和运动过滤历史。直射、间接、镜面、透射及自发光均提供诊断。 [阴影页](../lib/rendering/NativeShadowPages.cpp) · [屏幕光照](../lib/rendering/NativeScreenLighting.cpp) · [空间探针](../lib/scene_runtime/NativeVoxelLighting.cpp) | 现有探针是局部、低频近似。大面积墙角、屏幕外高频镜面和复杂透明反射需要更广域的 GPU 场景查询、方向化缓存和逐通道时域降噪。还需要动态局部灯、软阴影及跨资产、跨端统一的颜色管理与参考线性曝光。 |
| **天空与大气** | WGS84 曲率用于天空光学、近地雾和高空俯视的空气透视。散射包含 Rayleigh、气溶胶及臭氧消光。日月盘参与地平线遮挡和近地折射，月面使用反照与明暗细节，星场随恒星坐标转动。日月光照、大气和云海共享天气与时刻。 [大气着色](../shaders/viewport/native_voxel_atmosphere.glsl) · [环境输入](../lib/scene_runtime/NativeEnvironment.cpp) | 需要测量级气溶胶及低空雾输入、天空多次散射质量档、地面被云层遮挡时的局地空气透视，以及 HDR 下的光盘亮度、曙暮光和高空地球边缘对照。天体外观使用现有星表与月面数据，标定精度另行验收。 |
| **单云与云场** | 按屏幕足迹过滤近处云絮和风切细丝，在云边对密度细采样，在连续光线路段复用低频自阴影。专用体积历史使用实际云对象的风位移、随视深度和遮挡筛选。连续机位交替追踪半数像素并重建，切景和大步推进使用完整射线。地表云影继续读取该批对象。 [单云积分](../shaders/viewport/native_voxel_volume_cloud.glsl) · [云历史帧图](../lib/rendering/NativeCloudTemporal.cpp) | 近距离薄边仍要评估快速移动下的亮度跳变。大面积密云在完整追踪路径的成本偏高。降水、局部雾和多云层遮挡的一致性需要实景验收。 |
| **海面、海岸与水下** | 从场景快照获取频谱、风向、水体消光和已生成的尾浪与泡沫沉积。GPU 分级图集生成近处尾浪高度、斜率和泡沫，光学泡沫随时间和海流漂移、扩散和衰减。交叉中短波补充近中距离斜率，远处细波折入粗糙度。天空云倒影与屏幕反射、折射共用反向深度关系。 [海水着色](../shaders/viewport/native_voxel_ocean.glsl) · [尾浪计算](../shaders/viewport/native_voxel_ocean_wake.comp) · [海天空云反射](../shaders/viewport/native_voxel_ocean_sky.comp) | 海陆合成仍需优化帧耗时。近远海岸几何、屏幕外物体倒影、独立喷溅、真实浅水数据及水下焦散属于更高档实现。 |

### 跨模块底层仍需开发的能力

- **几何和贴图流送。** 现在按网格页预算，GPU 负责视锥与屏幕误差选级并生成 Vulkan 间接命令。更细的几何层级、能证明覆盖完整的 GPU 深度遮挡、合并间接批次、GPU 贴图缺页反馈及共享设备预算是下一层能力。应使用轨道到南港低空的连续路线核对闪变、显存峰值与缺页回退。[几何流送](../lib/rendering/NativeGpuClusters.cpp)
- **环境互相作用。** 当前海面、大气、云和地表已有共享光照，云历史读取当前合成深度。降水遮挡、云与雾的统一透射、海雾和岸浪以及海面专用时域稳定性，需要在合成场景中按同一份深度和天气版本验收。[合成顺序](../lib/rendering/NativeVoxelRenderer.cpp)
- **设备与产品。** 原生 Qt 和 B/S 各有输出适配器。独立进程目前分别拥有设备及驻留资源。多视口显存调度、编码与读回流水化、设备丢失和窗口换代恢复仍需通过实景压力测试。模型工作台、部分动画与诊断继续存在兼容入口。[Qt 原生输出](../gui/viewport3d/QtNativeVoxelOutput.cpp) · [B/S 图形工作进程](../app/web_view/main.cpp)

## 独立实拍入口

`vsgraysim_native_export` 从真实工程快照生成 `.vxdraw`。`vsgraysim_native_view` 用正式原生 Vulkan 帧图读回颜色、线性 HDR、反向深度、对象 ID、运动矢量及帧回执。离线采集也可使用 `VSGRAYSIM_RENDER_ONLY` 构建。场景导出需要完整产品构建和地球数据目录。坐标使用快照本地地理图表，单位是米。[导出命令](../tools/native_voxel_export.cpp) · [采集命令](../tools/native_voxel_view.cpp) · [台北数据约定](../AGENTS.md)

| 复查内容 | 参数 | 实拍重点 |
| --- | --- | --- |
| 地球与地形 | `--component earth`，可用 `--object taipei-terrain` 精确选择指定地形 | 同机位检查山脊和谷底起伏。低空连续镜头检查高程法线、贴图接缝以及全球与局部覆盖交接。轮廓对照源 DSM。材质细节对照原始影像。 |
| 体素目标 | `--component target --object 对象ID`，按需叠加 `--layer normal`、`--layer specular` 或 `--layer transmission` | 对照同一资产的轮廓、玻璃、金属高光、纹理和薄件。毁伤快照比较同部位深度、部件姿态、阴影与运动。 |
| 天空与大气 | `--component atmosphere --utc-hour 小时` | 按相同快照的 UTC 日期，从日盘掠过地平线到正午高空，再到夜空。固定曝光比较地平线颜色、蓝雾梯度、月面和星点。 |
| 单云 | `--component cloud --cloud-index N --aim-cloud`，可用 `--elapsed 秒数` 控制相同风场内演化 | 从云侧掠过下沿后穿过薄边，再转至云顶。从终端记录对象中心，固定对象索引与 UTC 时间，比较近中远轮廓、薄丝和阴影连续性。 |
| 单独海洋 | `--component ocean`，快照需要已配置的海洋。可用 `--elapsed 秒数` 重现同一波相。 | 单独检查海平线、海面波浪、天云倒影、日月高光和由水面下潜的光程。岸线和物体倒影使用 `combined` 的同机位补核。 |
| 综合光照 | `--component combined --layer direct`、`--layer indirect` 或 `--layer specular` | 固定曝光、太阳方向、相机与资产，分别核对阴影、局部反弹和反射。最后复拍完整合成，检查原生 Qt 和 B/S 帧回执使用同一快照。 |

采集命令示例使用 80 × 80 km 台北新数据。完整构建已就绪时，可执行下述命令。

```bash
mkdir -p build/module-captures
build/vsgraysim_native_export scene config/earth/taipei-80km.vscene.json build/module-captures/taipei.vxdraw
build/lib/rendering/vsgraysim_native_view build/module-captures/earth 1280 720 \
  100 1700 4500 0 100 0 --component earth --utc-hour 4 --warmup 12 \
  build/module-captures/taipei.vxdraw
```

海面和云场可选用带天气记录的台北沿海工程。`--utc-hour` 固定快照当日的太阳时刻，`--elapsed` 用于隔离采集中的云和波浪相位。需要沿完整仿真时间线验证天气或毁伤时，在相应仿真步分别导出快照。预热帧用来填充驻留资源与光照缓存。线性 PFM 用于对照光照量，色调映射预览用于对照观感。帧回执的 GPU 计时只涵盖渲染。完整仿真、读回、编码与传输各自计量。[台北天气工程](../config/earth/taipei-weather.vscene.json) · [数值、画质与性能验收](voxel_render_engine_delivery_plan.md#4-数值画质与性能门槛)

早期文档中的 VSG 帧编译、兼容层体积云历史、阶段性画质对照和地形数据样板仍可用于回归。原生路径的能力与剩余缺口按本页及对应源码解读。完成源码接入、GPU 验证、实拍观感、跨引擎对照和实时性能分别记录。

## 本轮独立采集结果

实际导出了台北 80 × 80 km、台北近海、台北陆地目标和全球体素地球快照。原生离屏路径采集了轨道、区域地形、独立目标与镜面光、黄昏、星空、月面、单云侧面与云顶、海面、水下及沿海综合画面。原始线性帧和部件回执一起保存在 `build/native-visual-modules/captures/final/`。

- 台北地形使用固定机位、UTC 和曝光比较大气调整。182,369 个有对象 ID 的像素保持相同覆盖，反向深度和对象 ID 文件逐字节一致。地形像素线性均值的蓝红比从 2.52 降至 2.11。
- 全球栅格路径在子瓦片采样遇到 NoData 时，保留请求地理范围并改采可解码的祖先源。轨道样板有效绘制页从 34 增到 90，采集时仍有更深层级沿用驻留父级。
- 台北近海与区域地形经过 Vulkan 校验层的离屏路径。新增光照和海洋通道支持实际采集，独立版本的帧图 CTest 通过。设备为 llvmpipe 软件 Vulkan，采集耗时不作独显实时指标。Qt 窗口、B/S 端到端、毁伤与完整仿真性能，以及 UE、Cycles 画质对标分别验收。
