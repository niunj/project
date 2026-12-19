# 可见光相机的模块边界与验收

| 模块 | 负责的数据与计算 | 接口 |
| --- | --- | --- |
| 仿真与体素引擎 | 几何、遮挡、碰撞、位姿、材质分配及仿真时钟 | 已提交的场景快照和取样时刻 |
| 光照与目标材质 | 光源的位置和辐照度，以及表面的反射、透射、发射和温度 | 现有光源状态、材质表、法线和贴图 |
| 大气与介质 | 按位置和时刻给出天空光、传播衰减和路径辐亮度 | `sampleEquipmentAtmosphere` 调用环境物理服务 |
| 场景辐射计算 | 组合表面状态、入射光和视线传播，生成入瞳三子波段辐亮度 | P0，W/(m²·sr) |
| 相机镜头 | 从视场与像元几何推导焦距，处理主点、径向与切向畸变、中心及边缘 PSF、近似离焦、渐晕、透过率和光圈 | `visible_camera_lens.frag`，新版 P2 为焦平面辐照度 W/m² |
| 相机探测器 | 光电转换、噪声、暗电流、固定图样、坏点、满阱、模拟增益、黑电平及 ADC | `visible_camera_detector.frag`，新版 P3 为整数 DN |
| 相机 ISP | 黑电平扣除、白平衡、颜色矩阵、固定成像增益及 sRGB 编码 | `visible_camera_isp.frag`，P4 |
| 发布与显控 | 携带曝光窗口、几何版本及相机配置版本，按产品格式显示 | `VisFrame` 可选扩展，Qt 和浏览器沿用现有订阅 |

新版通过 `camera_model` 启用。已有相机配置沿用已有输出和单位。新型号用 `profile_id` 与 `revision` 标识配置，标定参数修改时应递增版本。镜头、读出和 ISP 分别配置。

## 产品与时序

- `output: P0` 输出场景辐亮度。可见光三通道通过 `visible_rgb` 启用。
- `output: P2` 输出焦面加权标量辐照度，供光学和曝光检查。
- `output: P3` 输出 16 位容器的 RAW，按配置使用 4–16 位 ADC，格式为单色或交错 RGB。
- `output: P4` 输出相机 sRGB。`record_raw` 可一起发布生成该帧的 RAW。单点曝光通过 `record_aperture` 可一起发布对应的 P0 RGB。附带产品共用帧号、曝光窗口和场景版本。
- `exposure_samples` 支持 1–8。多点模式在 GPU 累积各子时刻的焦面辐照度，每次曝光执行一次探测器与 ISP。单点曝光沿用批处理。附带产品按装备配置启用。

三色型号采用三通道工程响应，单色型号对三个可见子波段的光电子求和。样例使用固定曝光、全局快门、简化薄透镜和合成标定参数。实测光谱响应、Bayer/去马赛克、滚动快门、在线曝光与对焦需要相应的相机实现与数据。畸变后落在现有入瞳栅格之外的区域输出零。雨雾、海面和水下传播属于环境与介质层，本版正式采集仍采用晴空陆地契约。

浏览器接口提供预览及采集元数据。精确 RAW 从设备帧的 `camera.raw_dn` 或测试导出取得。P4 彩色预览直接使用相机 sRGB，显示端调色和拉伸属于预览操作。

## 复现实测

```bash
export VSGRAYSIM_TAIPEI_DATA_ROOT=/home/mte/EarthData/Taipei80km
export VSGRAYSIM_EARTH_DATA_ROOT=/home/mte/EarthData/World.earth.tms_repo
export VSGRAYSIM_VOXEL_WORKER="$PWD/build/voxel_scene"

python3 tools/prepare_taipei_camera.py build/camera-reference/topic
build/gui/sim_earth_gui_tests --equipment-capture \
  build/camera-reference/topic/taipei-g63-eoir.vequipment.json build/camera-reference/capture
python3 tests/taipei_camera_capture_check.py build/camera-reference/topic build/camera-reference/capture
ctest --test-dir build -R 'simulation_offscreen_gpu_runtime|voxel_equipment_channels|voxel_gpu_process_equivalence' --output-on-failure
```

导出的 `*-raw-dn.bin` 为小端 uint16，`*-p0-rgb.bin` 为交错 RGB float32，`*-srgb.bin` 为交错 RGB uint8。对应 JSON 记录曝光与布局。台北专题用合成色卡核对同帧 P0、RAW 和 P4、双曝光 RAW 响应及静态单点和多点 P2。独立 GPU 测试核对运动场景的曝光积分。

## 场景主视口的光谱预览

场景设计器“工具 → 场景传感器波段”将当前局部场景相机切换到 TV 灰度、SWIR、MWIR 或 LWIR。“可见光场景”恢复原生彩色视口。入口采用既有 `Viewport3DOutput`，通过 `SceneSpectralOutput` 读取同一快照、相机、材质和 UTC，调用 GPU 辐射、镜头、探测器与 ISP。无需装备注册、订阅或显控窗口。默认预览为 640×400，参数属于合成工程配置。

光谱云读取 `NativeEarthViewSession` 发布的单云对象并复用原生密度函数。海面上方的预览将 `VoxelOcean::surface` 采样成 257×257 非均匀网格，使用现有水面光谱材质计算反射和热发射。海面预览精度取决于此网格，尚未复用原生海面逐像素求交、细波、持久泡沫及水下折射。运动海面需要重新发布采样网格，目前会重建传感器资源，不能视为已完成实时海洋传感器优化。

`camera_model` 现在支持红外单色 P0/P4 发布。红外 P0 附带的温度和发射率通道不会进入镜头卷积。波长用于光子能量换算，镜头可配置 `diffraction`、`temperature_k`、`emissivity`。衍射采用 Airy 中央瓣的高斯近似，自发射采用等效镜头温度与波段普朗克积分。现有畸变、离焦、渐晕、透过率、曝光、暗电流、PRNU、DSNU、读出噪声、满阱、ADC 和 ISP 继续生效。多镜片逐面追迹、鬼像、杂散光、实测光谱响应及标定仍需相应数据与模型。

验收入口为 `sim_earth_gui_tests --scene-spectral-capture <topic> <directory>`。它锁定机位和场景时刻，输出彩色及四波段 PNG 和 `spectral.json`。`render_readback_*` 是 GPU 提交、等待、读回与像素转换的墙钟时间，`total_preview_*` 另外包括环境与资源准备。`viewport_frame_*` 从视口整帧入口计时，另含各 feature 更新；不含 Qt 事件循环和最终屏幕扫描输出。场景暂停时这些数据仅表示预览性能。

中长波主视口默认使用 270–340 K 黑体等效信号计算显示窗，以展开较小温差。窗口仅在 ADC 后的 ISP 调整显示，不改变入瞳辐亮度或 RAW。可配置项为 `camera_model.isp.window_low/window_high`，单位是归一化线性探测器信号，默认 0/1。此显示窗不是根据像素反演的真实温度。

## 2026-12-12 场景主视口验收

使用台北新数据、G63 2.46 cm 目标和台北海岸场景，固定 UTC 2026-09-10 04:00、tick 0 和各自机位。原生彩色参考为 1440×900，传感器图为 640×400。对照图由原始 Vulkan 截图排版，没有额外调整图像对比度。G63 场景的 293 K / 323 K 参考板属于合成验证条件。

RTX 4060 Laptop GPU 短时采样，每个波段预热 2 帧后记录 10 帧。以下为视口整帧墙钟中位数 / 样本 P95，单位 ms；10 个样本的 P95 采用最大样本，只适合本轮短时比较。

| 波段 | G63 与地形 | 海岸、海面与云 |
|---|---:|---:|
| TV | 23.55 / 25.28 | 61.32 / 89.54 |
| SWIR | 27.24 / 30.21 | 37.91 / 38.83 |
| MWIR | 25.97 / 27.01 | 29.95 / 33.03 |
| LWIR | 28.28 / 28.61 | 43.88 / 49.32 |

首次波段切换的视口成本为 G63 2.22–2.95 s、海岸 0.36–1.26 s。切回彩色最后一轮分别为 1.78 s 和 0.50 s。退出光谱预览时显式恢复基础窗口和交互状态；调整后连续两轮 G63、一轮海岸的四波段切换及彩色呈现恢复检查均通过。GPU 相机链回归和 `voxel_equipment_channels` 通过。

本轮暂停场景，不代表动态海面、毁伤或完整仿真耗时。海岸 TV 当前仍未达到稳定实时预览。采样包括 GPU 提交/等待、读回、图像转换和视口 feature 更新，不是纯 GPU 时间，也不含 Qt 最终屏幕扫描输出。

光谱几何来自局部场景快照，原生地球额外加载的远景瓦片尚未全部并入传感器求交。海岸兼容地球采样器仍有 DEM 覆盖不完整告警，最终原生视口瓦片准备已完成；不能用这次局部预览断言全球光谱地球已接通。中长波固定显示窗会将较冷的天空压到黑色，不表示大气辐亮度为零。海面细波、泡沫、水下传播，以及实测镜头和材料标定仍需后续完善。

结果文件位于 `build/taipei-spectral-camera/scene-target-repeat/` 和 `scene-coast-release/`，各自 `spectral.json` 记录机位、UTC、恢复结果及分阶段耗时。对应排版图为 `scene-target-repeat-comparison.png` 和 `scene-coast-release-comparison.png`。

## 空中 F-16 / AH-64 的多波段参考场景

`tools/prepare_taipei_airborne_spectral.py` 在台北 G63 参考专题中加入已有带贴图的 F-16 和 AH-64，输出总览、战斗机近景和直升机近景三个机位。三个专题共享 `airborne.vscene.json`；打开其中任意 `.vtopic.json` 后，通过场景设计器“工具 → 场景传感器波段”切换，不需要显控软件。

材料定义分别在 `models/F-16/optical-reference.json` 与 `models/AH-64/optical-reference.json`，经既有 `sensor_materials` 分配到占用单元。蒙皮、座舱罩等效表面、翼面、发动机舱、喷口金属、尾梁和旋翼采用不同的波段反射率、发射率、初温与热惯性。TV 保留源贴图，红外采用各自材料与温度。喷口分区按源网格实际金属位置对齐；热区不是尾气体积。

本版复用目标曲面法线参与光照和热响应，不改变几何求交、占用或碰撞精度。MWIR/LWIR 的不透明表面恢复 `(1-emissivity)` 的入射太阳漫反射；无镜面分量的材质采用半球环境近似，避免错误地把太阳盘镜像投到漫反射蒙皮上。水面仍走独立镜面分支。

主视口支持 `camera.sensor_resolution`，默认 640×400，上限 1,048,576 像素；这里使用 960×600。保存相机时保留此参数。中长波遇到大于 380 K 的材料初值，预览用最高材料温度估算曝光上限，保护高温部件的 RAW 动态范围，使用 16 位 ADC；随后在 ISP 进行 `log_strength=120` 的单调压缩，兼顾常温机身与热源。`camera_model.isp.log_strength` 默认为 0，现有相机默认映射不变。这个显示窗不是测温反演。

复现：

```bash
export VSGRAYSIM_TAIPEI_DATA_ROOT=/home/mte/EarthData/Taipei80km
export VSGRAYSIM_EARTH_DATA_ROOT=/home/mte/EarthData/World.earth.tms_repo
python3 tools/prepare_taipei_spectral_camera.py build/taipei-spectral-camera
python3 tools/prepare_taipei_airborne_spectral.py build/taipei-airborne-spectral
build/gui/sim_earth_gui_tests --scene-spectral-capture \
  build/taipei-airborne-spectral/overview.vtopic.json \
  build/taipei-airborne-spectral/capture-overview
python3 tests/airborne_spectral_capture_check.py build/taipei-airborne-spectral/capture-overview
# fighter.vtopic.json / helicopter.vtopic.json 对应另外两个近景。
build/tests/sim_gpu_runtime_tests --optical-reference
```

测试对各波段使用完全相同的相机、UTC 与 tick 0，导出 PNG、`spectral.json` 和同帧 `*-p0-rgba32f.bin` / `*-raw-rgba32f.bin`。此诊断容器为 RGBA float32，RAW 的 RGB 值仍是整数 DN；它与装备发布链路的 uint16 RAW 文件布局不同。热波段 P0 的四通道为波段辐亮度 W/(m²·sr)、表面有效温度 K、发射率及距离 km。脚本检查有限值、ADC 范围、高温区未饱和，以及 RAW 重建显示与 PNG 的误差不超过一个 8 位灰阶。

四波段静态截图之后，测试前进一个固定仿真步，检查飞机平移、主尾桨相位与仿真时间一致；主桨和尾桨各抽查三个位置，体素射线和刚体射线必须命中同一部件、距离相差不超过 3 mm。随后检查 GPU 视口消耗 tick 1 的快照并保存 `LWIR-motion.png`，最后验证恢复彩色视口。该检查不等同于对所有 GPU 像素逐射线校验，也不代表飞行动力学已验证。

现有 G63 2.46 cm、中心地形 4 m 占用精度不变。新增四个不重叠的远景地形块使用同一台北数据及 32 m 占用单元，为空中传感器提供约 4 km 的地面背景；没有把原来的近景精度降低。为遵守已有图集预算，此派生场景对目标显示图集采用每裁剪块 6 个纹素的重采样，原始模型贴图与其他场景不改。F-16 沿用 `source_clipped` 及 max_dimension 128；AH-64 机身、主桨、尾桨沿用 9 cm、6.5 cm、2.7 cm。显示精细曲面不代表物理单元同样细。

边界：所有机型温度、光谱参数和相机参数均为合成工程初值，不能称为实测机型红外特征。当前包含波段普朗克发射、反射、大气路径、既有热惯性响应、镜头与探测器处理，但没有尾气谱线辐射、完整共轭传热、真实多层座舱玻璃、多镜片逐面追迹或实测标定。蒙皮近似等温处在热像中本来可能缺少可见光涂装细节；进一步真实细化需要热边界条件与材料数据。天空压黑来自显示窗，并非辐亮度为零。直接太阳遮挡目前沿用云影，未新增机体自遮挡求解。远景地形热材质也属于工程分类，不是地表实测温度。

### 空中目标最终实拍结果

RTX 4060 Laptop GPU，UTC 2026-09-10 04:00，960×600，预热 2 帧、每波段记录 10 帧。下表是视口整帧墙钟中位数 / 样本 P95（ms），含 GPU 等待、读回、像素转换和 feature 更新，不是纯 GPU 时间。10 帧的 P95 取最大值。

| 波段 | 双机总览 | 战斗机近景 | 直升机近景 |
|---|---:|---:|---:|
| TV | 39.59 / 42.75 | 55.32 / 58.10 | 37.86 / 38.63 |
| SWIR | 39.51 / 41.49 | 54.06 / 56.69 | 41.33 / 42.28 |
| MWIR | 55.34 / 67.52 | 47.33 / 51.85 | 39.05 / 39.69 |
| LWIR | 64.66 / 68.11 | 51.12 / 78.35 | 39.11 / 41.22 |

三个机位均完成彩色恢复、tick 1 运动检查与六个旋翼接触射线检查。每组 PNG 均与同帧 RAW 的显示映射吻合（最大误差小于 0.5 灰阶）；中长波最高可见表面约 620 K，ADC 未饱和。短波固定曝光下少量喷口像素达到满量程，这是本次配置的饱和结果，不宣称短波热源细节全部保留。

最终缓存已热的各波段首次切换 2.54–3.50 s；此前首次编译的 TV 曾达到 38.34 s，仍存在启动开销。三个机位原生首帧分别为 12.37 / 12.03 / 12.71 s。场景暂停时测得上述性能，尚未测量本场景的完整动态仿真或毁伤周期，不据此声称已实时。

`vsgraysim_scene_designer`、`sim_earth_gui_tests`、`sim_gpu_runtime_tests` 构建成功，完整 GPU 回归通过，包括法线/几何距离、热反射、焦面与探测器、动态遮挡、毁伤发布和多装备检查。实拍目录为 `build/taipei-airborne-spectral/capture-{overview,fighter,helicopter}`，对照图为同目录上层的 `{overview,fighter,helicopter}-comparison.png`；排版没有额外拉伸图像对比度。

## 海面双机、CG-57 与动态光学介质

`tools/prepare_taipei_airborne_spectral.py build/taipei-air-sea-spectral --background ocean --ship`
生成独立海面专题，复用台北新数据配置、EGM2008 海平面参考和已有海洋模型，加入真尺寸 CG-57、F-16、AH-64。四个机位为 `overview`、`fighter`、`helicopter`、`ship`，共享同一场景。专题显式关闭 `earth.scene_context`，避免全球影像/DEM 的平面海域遮住动态海面；其他专题默认行为及地球视图不变。64 km 海面范围的 `bottom_m=-1000` 只是容纳球面曲率的计算下界，不是测量海底。

F-16 的 `models/F-16/optical-exhaust.json` 通过既有对象 provenance 和检查点保存。`sampleVoxelExhaust` 使用对象当前位姿与场景时钟生成喷口、轴向、半径、长度、温度与四波段消光系数；原生彩色与传感器 P0 使用同一积分函数。其实现是有限体积内的灰气体 LTE 普朗克发射与 Beer–Lambert 消光，含随时间变化的混合和轴向压力调制，受最近不透明表面遮挡。传感器波段积分采样既有响应函数，随后仍经过大气、镜头、探测器和 ISP；不是给输出图片叠加火焰贴图。原生可见光转换为引擎场景单位时使用固定曝光尺度，尚未做绝对辐射标定。

喷流没有占用单元或刚体，不改变碰撞。该轮最初支持 8 个介质，后续视觉时序扩至 16 个（见下节）；不包含发动机实测谱线、CFD、热扰动折射、多介质交叠的精确联合积分及云内耦合散射。热波段 P0 的温度/发射率诊断仍描述背后被射线击中的表面，不是混合气体亮温。曝光保护采用喷流辐亮度上界估计，ISP 压缩参数为 1200；该压缩不替代 RAW。GPU 回归包含前景喷流增加 MWIR、背后喷流被实体遮挡、零消光不改变结果三个检查。

CG-57 沿 8 m/s 预设航线运动，叠加现有波浪姿态响应，海洋快照累积航迹和持久泡沫。该参考航线是 prescribed、不可断裂的演示对象，不是这次新增船舶推进或浮力验证。船体仍使用原有体素精度，现阶段热材质为合成基础涂层，尚未逐部件校准烟囱等热源。传感器读取同一泡沫历史，改变反射率和发射率；与原生精细船体轮廓泡沫的着色核不同，不声明逐像素一致。

AH-64 主桨 286 rpm、尾桨 -1130 rpm，继续使用独立体素部件、载体变换和正式 `rotor_drive`。抽样检查两组各 3 条体素/刚体射线命中与距离一致。视频每帧前进 40 ms 仿真时间，记录当前时刻桨叶形状；这是离散快照，会出现高速转动采样混叠，不是长曝光旋翼运动模糊。

动态实拍命令：

```bash
build/gui/sim_earth_gui_tests --scene-spectral-motion \
  build/taipei-air-sea-spectral/overview.vtopic.json \
  build/taipei-air-sea-spectral/capture-final
```

测试先同机位同 UTC 保存四波段与 RAW，再按总览、喷口、旋翼、船尾四段录制 300 张实际 Vulkan 帧。末尾保存同一时刻的 `wake-{TV,SWIR,MWIR,LWIR}.png`。`spectral.json` 分别记录每 40 ms 仿真推进、原生绘制与读回、两者相加的墙钟时间，PNG 编码另行执行，不包含在计时中。每段稳定统计丢弃头 3 帧；视频按 25 fps 编码仅代表播放时序，不代表程序实际达到 25 fps。

### 海面最终实拍与性能

RTX 4060 Laptop GPU，彩色 1440×900，传感器 960×600。最终视频 `build/taipei-air-sea-spectral/air-sea-effects.mp4` 为 12 秒 / 300 帧，顺序为总览、F-16、AH-64、CG-57 船尾。源船模型船首为 +Z，航线按 +Z 修正，避免倒航使尾流出现在船首。末帧海洋快照含 20 个波包与 90 个持久泡沫项。

| 机位 | 原生绘制+读回中位数/P95 ms | 40 ms 仿真推进中位数/P95 ms | 两者相加中位数/P95 ms |
|---|---:|---:|---:|
| 总览 | 76.38 / 85.74 | 0.26 / 0.32 | 76.64 / 85.98 |
| 喷口 | 72.96 / 86.23 | 0.30 / 0.34 | 73.30 / 86.53 |
| 旋翼 | 51.57 / 61.77 | 0.34 / 0.40 | 51.94 / 62.14 |
| 船尾 | 49.72 / 98.98 | 0.34 / 0.39 | 50.03 / 99.31 |

全片绘制+读回中位数 54.73 ms、P95 91.51 ms；仿真推进与截图合计 55.06 / 91.90 ms。这个场景使用预设运动，不代表完整动力学、毁伤、浮力或装备多任务性能，当前也没有达到稳定 30 fps。

静态传感器整帧墙钟中位数/P95（ms；含读回和视口更新）：

| 波段 | 总览 | F-16 近景 | AH-64 近景 |
|---|---:|---:|---:|
| TV | 60.77 / 65.70 | 68.34 / 92.21 | 72.00 / 81.60 |
| SWIR | 51.15 / 57.46 | 49.87 / 51.87 | 82.86 / 103.91 |
| MWIR | 64.58 / 65.04 | 63.80 / 70.07 | 56.62 / 63.55 |
| LWIR | 58.43 / 59.19 | 58.88 / 61.90 | 71.59 / 73.50 |

三组均完成旋翼六条抽样射线一致性和返回原生彩色检查。F-16 近景中长波最高表面温度约 620 K，RAW 未饱和，重建显示与 PNG 最大误差小于 0.5 灰阶。短波喷流在本次固定曝光下有饱和。中波为了保护喷口和喷流压低曝光，常温海面 RAW 只占少量 DN，暗部细节与噪声仍有明显局限；未用后期局部增亮掩盖。长波舰船均匀涂层缺少细分温度，后续需要独立热源、传热和实测数据。原生舰体倒影边缘仍可见细碎暗线，本次没有改动海洋公共着色器去掩盖。

本轮 `vsgraysim_scene_designer`、`sim_earth_gui_tests` 构建通过；专题契约回归、完整 `sim_gpu_runtime_tests`、两个近景 RAW/PNG 检查均通过。日志归档在 `build/taipei-air-sea-spectral/validation/`。海面场景不包含地形占用，地球配置仍引用台北新数据；不把这次离岸演示当作地形毁伤验证。

## 船载/机载发射与直升机坠落的视觉时序

`tools/prepare_air_sea_visual_sequence.py build/taipei-air-sea-sequence` 生成可以直接在场景设计器打开的 `sequence.vtopic.json`。轨迹、事件、旋翼停转和光学介质都保存在同一场景定义中；录制程序只推进时钟、切换相机和波段，没有在截图上添加爆炸或修改目标姿态。

这是固定分镜的演示，不包含制导、寻的、拦截求解或武器效能预测。两枚飞行道具复用现有 AGM-114 外形，不表示真实 CG-57/F-16 的武器挂载组合。1 s 船载道具开始上升，2.8 s 机载道具离开，4.8 s 第一次闪光，5.2 s 触发手工指定的结构断裂和随后偏心扰动。断裂位置、作用量、温度和有效体密度均为演示参数，不能作为真实机型受击结论。占用、曲面显示和碰撞精度保持不变。

可复用实现：

- 每对象可声明 `optical_emitters`，保留既有 `optical_exhaust`。支持 `jet`、`fire`、`smoke`，场景时钟的起止/淡出、生成长度、膨胀、漂移、冷却、场景或部件坐标以及浸水停火。活动上限 16，超限显式报错；声明和检查点保留参数。
- 彩色与传感器共用介质取样及射线积分。烟的消光拆成散射和吸收，热发射乘吸收份额；波长相关散射衰减是工程近似，尚无实测气溶胶/燃烧谱。按距离排序改善分离介质合成，交叠介质和云烟耦合仍非完整联合积分。
- 烟迹位于已经经过的路径段，随时间增长、漂移和消散；飞行道具消失后烟迹继续存在。坠落机身的烟柱仍是随部件运动的局部近似，并非完整历史涡流或 CFD。
- `rotor_drive` 增加可选 `stop_seconds` / `spin_down_seconds`，转速平滑减至零，角度使用转速积分。载体断裂时，旋翼挂点重新关联到最近的分离部件；动态载体的子步更新读取实际刚体姿态。自身载体与驱动旋翼不互撞，其他对象及射线仍使用原有精确形状。挂点归属按占用块包围盒确定，不能替代任意复杂机械关节模型。
- 该演示的固定步长为 5 ms，以容纳高速精细旋翼既有的 256 碰撞子步上限。体素分辨率没有降低。断裂后使用现有重力、接触和水体作用，局部热源用既有 `thermal_response` 时序；不包含燃烧质量耗散、共轭传热或桨盘气动解算。

`--scene-spectral-sequence` 记录 300 张原生彩色帧，并在船载发射、机载发射、闪光、断裂、下落、近水及落水七个时刻，按同一相机、同一 tick 输出四波段 PNG 与 P0/RAW。`tests/air_sea_sequence_capture_check.py` 检查辐亮度有限、RAW 为有效整数 DN，以及 PNG 确实来自该 RAW 的 ISP 显示曲线。录像按 25 fps 播放，不代表实际计算达到这个速度。

首次完整录制曾被系统终止，未将其作为通过结果。随后限制了烟火采样循环展开，并移除了场景多波段视口不会使用的旧云场绑定：这个视口始终通过 `setNativeCloudField` 使用当前单云对象。后一轮完整录制成功，进程采样峰值约 3.8 GiB；前一轮终止原因没有取得内核证据，因此不能将修复前后差异直接称为已测得的 OOM 改善。

### 视觉时序最终验收（2026-12-12）

最终数据在 `build/taipei-air-sea-sequence/capture-final/`。`launch-hit-fall.mp4` 为 1440×900、300 帧、12 秒、25 fps 的实际 Vulkan 彩色帧编码，无音轨。`sequence-contact-sheet.jpg` 为七阶段缩略图；`all-stages-bands.jpg` 为全部阶段彩色及四波段对照，`impact-bands.png` / `falling-bands.png` 保留 960×600 传感器原图。图表只拼接和缩小，没有重新调曝光或局部增亮。四波段目前是七组同机位同 tick 关键帧，不能称为四路连续录像。

最终记录最大 3 个机身刚体块，断裂前后占用数和质量守恒；旋翼减速停转，尾桨随分离尾段，传感器实例变换与刚体一致。机身原点高度从 100 m 降到 83.67 m、24.10 m，落水阶段为 -1.08 m。位置单位是场景局部米；该高度不是实测飞行轨迹。完整 `sim_gpu_runtime_tests`、`sim_voxel_scene_tests` 及 28 组 P0/RAW/PNG 独立检查通过；检查日志归档在 `validation/`。

RTX 4060 Laptop GPU 本次全片墙钟统计如下。原生渲染包含读回，不是纯 GPU 计时；物理列包括该场景每 40 ms 的 8 个固定子步与事件处理，但不包含四路传感器同时运行。PNG 压缩、波段切换和关键帧导出不计入这两列。全片统计包含相机切换和毁伤变化，不应称为固定镜头稳定帧率。

| 项目 | 中位数 ms | P95 ms | 最大 ms |
|---|---:|---:|---:|
| 原生彩色绘制及读回 | 35.39 | 100.50 | 125.96 |
| 推进 40 ms 仿真时间 | 23.52 | 398.27 | 1863.49 |

三个含事件的更新分别为 2.26、421.18、1863.49 ms。尚未达到稳定实时；没有将独立的 P95 相加伪称端到端 P95。本轮总录制墙钟约 208.2 s，采样进程峰值 RSS 3738.9 MiB；墙钟包含场景加载、关键帧传感器构建/导出与 PNG 保存，不能用视频 12 s 或 25 fps 代表运行性能。

视觉检查仍存在明确不足：持久尾烟的分段弯折可见，机身烟柱没有完整历史随流输运；短波高温像素会饱和（闪光阶段 6720/576000 像素），中波为保护高温信号牺牲常温海面细节；船体倒影有既存碎暗线。火焰、烟温、气溶胶和机体热源均为工程演示参数，尚非实测标定，因此这一轮验证的是场景时序与多波段链路贯通，不能称为实拍级真实度或真实武器特征仿真。


## 海洋、云与天空的短波/中波/长波环境链路（2026-12-12）

这轮只细化场景主视口的环境辐射输入和显示映射。占用、刚体、碰撞形状、台北影像/高程数据及原生彩色环境渲染不变。`BandRT` 的新入口是可选的，既有装备运行时未显式配置时沿用原有环境路径，不把场景预览改动声称为所有装备均已重新标定。

职责与实现：

- `SpectralAtmosphere.h`：波段灰体 LTE 大气剖面，包含气温、垂直递减率、有效吸收尺度高度和地球曲率。用既有光谱晴空天顶查询确定参考光学柱，再积分随高度变化的普朗克源项；天气气温改变源项，不重新拟合回同一亮度。它继承原有天顶基准，不能取代逐谱气体吸收数据库或探空廓线。
- `spectral_environment.glsl`：云内源项按实际采样高度计算温度与普朗克辐亮度，按光学厚度前向合成；大气与云共同衰减和发射。短波保留太阳单次散射及漫射天空闭合项，单次散射反照率 0.85 是显式的工程假设；热波段目前按吸收主导的云处理。相同高度、温度的厚云不会被人为画上可见光式明暗纹理。路径源项不再取决于背景表面是否带特定热材质标志。
- `setSceneOceanSpectrum` / `setSceneOceanWakes`：直接读取 `VoxelOcean` 的振幅、波数、方向、频率、相位和扰动包。细波导数用于光学法线，亚像素部分转入剩余斜率方差；不再用随机法线制造假细节，不把已解析的斜率能量重复计入风速粗糙度。水面输入温度保持为皮肤温度，波纹对比来自反射方向、发射率、泡沫和传播，不来自按波峰波谷编造温差。微表面反射仍是有效波段参数近似，没有引入测量复折射率谱；局部地球曲率法线与几何交点中的细致大地水准面也不是完全相同的法线模型。
- `SceneSpectralOutput`：提供同一场景快照的云、海面、天气和时钟；保留镜头、衍射/PSF、镜头热发射、探测器与 ADC。中长波显示使用全局 RAW 的 0.5% / 99.5% 分位灰度窗，最小窗宽限制噪声过度放大。每 8 帧更新一次，只重新执行 ISP，不做局部增强。窗口写入截图参数，RAW/P0 原值保留；显示端可以裁掉少量极端值，这不等于传感器饱和，也不代表恢复了被 ADC 丢失的细节。

自动检查包含：零吸收不发热辐射、气温升高增加红外辐射、观察高度/仰角改变天空辐射、同温水面/天空/空气的热平衡、冷云和冷空气的独立源项，以及改变显示窗时 P0/RAW 逐值不变。实际截图检查相机、UTC、几何距离完全一致，海水没有新增虚假温差，ADC 整数值及 ISP 重建与 PNG 一致。完整仿真动力学没有在这一轮重新计时，静态视口耗时不能代表完整仿真性能。

复现入口：`build/taipei-spectral-environment/environment.vtopic.json` 保留原海况/UTC/云量，移除目标以单独观察环境；`cloud-side.vtopic.json` 靠近同一确定性云区；原完整场景仍使用 `build/taipei-air-sea-spectral/overview.vtopic.json`。截图命令仍为 `sim_earth_gui_tests --scene-spectral-capture TOPIC OUTPUT`。验收脚本为 `tests/spectral_environment_capture_check.py`。本地 `build` 下文件是生成的验证产物，不是必须提交的源码依赖。

物理依据与适用边界：水面定向发射率及反射天空应联合处理，可参考 [Nalli 等的水面温度辐射传输研究](https://journals.ametsoc.org/view/journals/atot/20/12/1520-0426_2003_020_1810_rooals_2_0_co_2.xml)；云在热红外中的信号取决于光学厚度及有效发射层温度，可参考 [EUMETSAT 可见光与红外遥感基础](https://training.tools.eumetsat.int/asmet/asmet1/print_5.htm)。这些依据用于约束计算方向，不证明当前参数已达到计量标定精度。云滴粒径/相态、实测液态水含量、逐谱气体廓线、海水复折射率和皮肤温度观测仍是进一步提高真实性所需的数据。当前场景传感器入口保留原有最多 64 个单云对象的显式容量检查，不会静默丢云；更高云量需要另行扩展该 GPU 参数存储。

### 环境多波段实拍结果

实际 Vulkan 截图位于 `build/taipei-spectral-environment/`：`environment-before-after.png` 为同机位同 UTC 的基线对照，`cloud-side-bands.png` 为近云四图，`full-scene-bands.png` 为保留飞机、直升机、舰船的完整场景。后两者是新机位/完整场景验证，不冒充同机位修改前后对照。中长波对比包含全局灰度窗变化；各目录同时保留物理辐亮度 P0、探测器 RAW 和实际窗口参数，可以区分环境计算与显示映射的改变。

960×600 传感器预览，10 帧稳定样本，整视口墙钟（包含读回、Qt 更新及周期性全局灰度窗计算）：

| 波段 | 修改前中位数 / P95 ms | 修改后中位数 / P95 ms |
|---|---:|---:|
| SWIR | 57.09 / 59.30 | 95.40 / 101.50 |
| MWIR | 54.49 / 63.46 | 76.13 / 118.82 |
| LWIR | 56.00 / 61.34 | 74.81 / 119.34 |

新增云/空气积分增加了计算量，虽然移除了重复的半球环境积分，仍比旧简化模型慢；中长波 P95 还包含每 8 帧的 RAW 读回及灰度窗计算。10 个样本的 P95 实际接近最大样本，不能外推为长时间运行尾延迟。这轮没有宣称性能提升或实时达标。

完整 GPU 回归、额外的热平衡/冷云/冷空气/显示窗验证、同机位距离一致性及三组场景 P0/RAW/PNG 检查均通过。高温喷口与常温海面同屏仍受到曝光和 ADC 动态范围约束；不能靠显示窗恢复已经量化掉的暗部信号。云边层次比固定温度片状结果更合理，但厚云内部、云雾交叠和远处波面仍需更精细的气象参数与积分验证。这里不把结构通过或观感改善称为计量准确或实拍等效。

### Scene spectral preview: cloud candidates, GPU window and dual readout (2026-12-13)

The scene viewport keeps the aperture radiance → lens/focal irradiance → detector
noise/full well/ADC → ISP chain. Voxel occupancy, deformation, collision and
measurement geometry are not changed by these preview controls.

* `spectral_environment.glsl` builds two 32-bit cloud candidate masks per ray.
  The 48 transport samples and four sun-optical-depth samples still evaluate
  the same native density kernel, in object order. A reference switch on
  `BandRT` executes the original all-object scan for numerical comparisons.
* `VisibleCameraModel::Isp::gpuPercentileWindow` opts into a three-dispatch
  65,536-bin GPU histogram. It samples every fourth pixel, uses four atomic
  shards, and finds the 0.5/99.5 percentiles. It removes the viewport's full RAW
  readback, CPU sort and second ISP submission. Bounds are read back only for
  diagnostic capture. The default for existing equipment profiles is false.
* `dualExposureRatio` defaults to 1. A larger ratio enables **two independent
  detector readouts of one frozen focal snapshot**. Short RAW retains the
  high-radiance range; long RAW improves background quantization. Both contain
  shot/read/NETD/fixed-pattern terms, dark charge, full-well clipping and integer
  ADC values. The ISP blends exposure-normalized values, reducing the long
  readout weight between 70% and 90% of its ADC range. Its histogram uses log
  spaced bins to retain sub-short-DN precision. This is NOT sequential-exposure
  motion compensation or a claim that every real detector supports HDR.
* The viewport retains its short exposure and chooses the longer integration
  within the original nominal integration and a 340 K background headroom
  bound. Both integration times and their ratio are exported in capture JSON.
  Long RAW is exported separately, never mislabeled as a short-exposure RAW.
* `histogramContrast` is an optional monotonic global CDF blend in the ISP,
  after ADC merging. The thermal scene preview uses 0.40. It allocates more
  display levels to the dense sea/background distribution without spatial
  sharpening, halos, or changing physical radiance. This also amplifies some
  residual detector nonuniformity; it is not newly measured scene detail.
  Default equipment profiles use 0. Manual `setDisplayWindow` disables auto
  mapping. SWIR retains its fixed display mapping.
* Preview image transfer reuses `GpuContext`'s mapped staging buffer, command
  buffer/fence and a persistent CPU vector. Float RAW/P0 remain untouched.
  Optional Vulkan timestamps report trace, spectral shading, lens, detector(s)
  and combined histogram/ISP separately. They are not full-simulation timings.

Reference material (qualitative, not radiometric calibration):

* Sensors Unlimited's [official media library](https://www.sensorsinc.com/technology/media-library)
  identifies its swimming-pool picture as SWIR. Water is dark and submerged
  parts lose visibility; it illustrates a wavelength-specific response rather
  than grayscale visible imagery. Exposure and water conditions are unspecified.
* The FLIR [M364C product page](https://marine.flir.com/en-us/marine-cameras/fixed-mount/flir-m364c)
  includes a grayscale marine thermal example with visible wave texture and
  a warm boat. Its other colored examples use visible/thermal fusion; these
  must not be treated as pure infrared validation. No temperature truth or
  exposure metadata accompanies the sample picture.
* The [M500 specifications](https://marine.flir.com/en-us/marine-cameras/fixed-mount/flir-m500)
  identify a cooled MWIR InSb detector. Product exterior photographs and video
  thumbnails were excluded from the real infrared image reference set.
* FLIR's [Infrared Imaging & Radiometry Handbook](https://support.flir.com/Answers/A4456/IR_Imaging_Radiometry_Handbook.pdf)
  describes cycling integration times for superframing. The current frozen
  scene preview is a limited dual-readout approximation, not that complete
  temporal acquisition process.

Physical limits remain: grey-band atmosphere, assumed cloud droplet albedo and
band-average sea optics are engineering approximations, not measured line-by-line
spectroscopy or weather calibration. Reference photographs cannot establish
absolute temperature/radiance accuracy. Numerical regression checks radiative
invariants, ADC products and their displayed mapping separately.

The persistent readback allocator additionally prefers `HOST_VISIBLE |
HOST_COHERENT | HOST_CACHED` when the buffer's memory type mask supports it.
Uncached coherent/BAR memory was a measured CPU-read bottleneck on this laptop.
Devices without cached coherent memory retain the coherent fallback; no missing
invalidation or reduced signal precision is introduced. The same batch-readback
regression covers image and buffer products.

### Verified preview results (RTX 4060 Laptop, 960 × 600, 64 stable frames)

Actual Vulkan captures: `build/taipei-spectral-speed/verified-{full,environment,cloud}`.

The full scene uses the same Taipei data, camera, UTC and tick 0 as the pre-change captures. Values below include rendering, the complete camera chain, host readback and CPU image conversion; they are **not full simulation timings**.

| Band | Full scene median before → after (ms) | P95 before → after (ms) | Final Qt viewport median (ms) |
|---|---:|---:|---:|
| SWIR | 109.17 → 33.16 | 121.17 → 43.53 | 40.64 |
| MWIR | 73.99 → 16.97 | 116.79 → 22.00 | 24.05 |
| LWIR | 62.22 → 17.00 | 96.83 → 19.87 | 23.59 |

Controlled cloud comparison uses the same final pipeline with only the candidate-mask diagnostic switch changed. GPU spectral shading (cloud/air/ocean shading combined, not an isolated cloud timer):

| Band | All-object scan (ms) | Candidate mask (ms) |
|---|---:|---:|
| SWIR | 47.44 | 14.32 |
| MWIR | 29.49 | 8.76 |
| LWIR | 28.42 | 8.51 |

Full functional GPU regression and scene-designer/test-program builds passed. Independent capture checks found identical P0 radiance, geometry/ranges and short RAW for these cases; dual RAW remained integer ADC output, and CPU histogram/HDR/ISP reconstruction matched PNGs within one 8-bit level. The Vulkan validation layer is unavailable on this machine.

Near-cloud screenshots still show cloud-base striping and distant polygonal surface artifacts in both reference and optimized versions. This pass preserves the existing integration precision; it does not claim those artifacts or the remaining LWIR nonuniformity have been solved. A subsequent optical-depth-adaptive integration/surface-continuity investigation is required. The first attempted old near-cloud capture was killed (exit 137); it was excluded from timing conclusions and replaced by the final controlled reference capture.

Reproduce GPU tests with `build/tests/sim_gpu_runtime_tests --spectral-preview`. Capture with `VSGRAYSIM_SPECTRAL_BENCH_FRAMES=66 build/gui/sim_earth_gui_tests --scene-spectral-capture <topic> <output>` and the normal Taipei/global data environment variables. `VSGRAYSIM_SPECTRAL_REFERENCE_CLOUD=1` selects the all-object reference. `tests/spectral_preview_capture_check.py <before> <after> <report.json>` checks the saved products and writes an unretouched comparison sheet.
