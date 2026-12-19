# 自研 Vulkan + Voxel 引擎架构与软件分工

2026-12-18 · 对照 `no-vsg-product` 和凯库拉精细场景。文中的“现有”指可定位的代码路径，“建议”指尚待落地的边界。[统一 SDK 和跨端视口接入](engine_sdk.md)已接入四个程序，保留原物理精度。

[目标模块分层与业务接入设计](engine_module_layers.md) · [按程序查源文件](engine_product_sources.md) · [接口、时序与接入示例](engine_service_interfaces.md) · [原生构建配置](../CMakePresets.json) · [样板工程](../config/earth/kaikoura-detail.topic.json)

## 1. 总体设计

**一份工程可以启动多次独立仿真。每次仿真只有一个世界写入方，多个视口和装备读取带版本的状态。** 同一个人可以在设计器编辑下一版工程，同时在显控观察已发布的上一版。改变观察机位、分辨率、曝光、显控布局或关闭窗口，都不应改变仿真时间、碰撞体或测量结果。

建议以三个边界组织软件。

| 边界 | 拥有的状态 | 对外承诺 |
|---|---|---|
| 引擎库 | 体素世界、物理状态、环境、模型、测量、显示页、GPU 资源 | 给定状态和时间生成可查询的快照、帧和数据产品。核心不持有窗口、用户或租约 |
| 运行与服务 | 工程修订、运行实例、工作进程、订阅、命令、恢复、视口会话 | 将请求路由到正确的世界和时间，按客户端分发结果 |
| 应用与宿主 | 编辑工具、相机手势、窗口、控制台、图表、工作区、用户选择 | 把用户意图转换为命令，展示服务确认的状态。Qt 负责本地窗口，远程端按能力使用服务 |

### 现有进程和数据路径

| 正式程序 | 启动入口 | 从入口跟到实际执行 |
|---|---|---|
| `vsgraysim_scene_designer` | [设计器入口](../app/scene_designer/main.cpp) | [编辑窗口](../gui/SceneDesignerWindow.cpp) → [场景编辑](../gui/native_earth/ProductScene.cpp) → [世界事务](../src/earth/VoxelScene.cpp) |
| `vsgraysim_sim_control` | [主控入口](../app/sim_control/main.cpp) | [主控窗口](../gui/SimulationControlWindow.cpp) → [工作进程客户端](../gui/SimulationWorkerClient.cpp) → 本地进程或远程运行 |
| `vsgraysim_control` | [显控入口](../app/control/main.cpp) | [总显控](../gui/display/ControlWorkbench.cpp) → [装备会话](../gui/display/EquipmentSession.cpp) → [面板处理](../gui/display/PanelProcessing.cpp) |
| `vsgraysim_sim_service` | [服务入口](../service/main.cpp) | [会话和调度](../service/SimulationService.cpp) → [仿真工作进程](../service/SimulationEngineWorker.cpp) 或 [视口工作区](../service/WebWorkspace.cpp) |

```mermaid
flowchart TB
  D["Qt 场景设计"] --> E["本地暂停编辑世界"]
  D -->|共享布局和发布| S["仿真服务 HTTP /api/v1"]
  E -->|保存| P["工程与发布包"]
  S --> P
  M["Qt 仿真主控"] -->|本地模式启动| W["引擎工作进程"]
  M -->|服务模式连接| S
  S -->|为运行实例启动| W
  P -->|固定修订| W
  W -->|按测量需求| G["测量工作进程"]
  W -->|状态和场景发布| B["实时归档与 Broker"]
  G -->|装备帧| B
  B --> M
  B --> C["Qt 显控与装备子窗口"]
  E --> V["原生地球视口会话"]
  M --> V
  C --> V
  V --> Q["各自进程内的 Qt Vulkan 窗口"]
  S -->|独立视口| R["原生离屏输出"]
  R -->|图像和帧标识| F["远程客户端"]
```

图中的工作进程代表两种部署方式共用的入口，每个运行实例有自己的状态。Qt 主控本地启动自身的 `--engine-worker`，服务模式由服务管理工作进程。两个宿主都能进入 [runSimulationEngineWorker](../service/SimulationEngineWorker.cpp)。窗口内的 GPU 资源按进程和逻辑设备管理。跨进程共享的是版本、数据和归档，不能互传 C++ 对象指针或裸 Vulkan 句柄。

**当前边界仍有交叉。** 三个 Qt 程序共同依赖 `vsgraysim_gui_lib`、`vsgraysim_viewport3d` 和较大的 `vsgraysim_runtime`。主控和服务都依赖 `vsgraysim_engine_worker`。这有利于复用，但也让界面能触达过多内部对象。后续应先收窄可调用接口，再拆库和搬文件。

## 2. 现有模块从底层到上层

每行给出首选阅读入口。文件名中保留的 `rocky_env` 命名空间、`rocky_map` 配置键和 `vsgraysim_` 前缀不能单独用于判断链接依赖。

| 模块 | 核心文件 | 职责与产物 |
|---|---|---|
| 坐标、姿态和时基 | [simcore](../lib/simcore/)、[NativeSnapshotMath](../include/vsgraysim/earth/NativeSnapshotMath.h)、[TimingBus](../include/vsgraysim/kernel/TimingBus.h) | 大地锚点、局部米制坐标、姿态和固定步进。世界位置保留双精度，显示发布时再打包 |
| Vulkan 设备与内存 | [VoxelDeviceContext](../lib/voxel_vulkan/VoxelDeviceContext.h)、[VoxelGpuAllocator](../lib/voxel_vulkan/VoxelGpuAllocator.h)、[VoxelFrameContext](../lib/voxel_vulkan/VoxelFrameContext.h) | 队列、分配、在途帧与完成信号。渲染和测量有各自的设备使用路径，不能假定它们总共享设备 |
| 帧图、任务和着色器 | [NativeFrameGraph](../include/vsgraysim/render/NativeFrameGraph.h)、[VoxelTaskScheduler](../include/vsgraysim/render/VoxelTaskScheduler.h)、[着色器清单](../lib/rendering/CMakeLists.txt)、[GLSL](../shaders/viewport/) | 调度准备工作，声明缓冲和图像读写，编译通道顺序、传输和屏障，记录 Vulkan 命令 |
| 原始资产与烘焙 | [NativeModelSource](../src/earth/NativeModelSource.cpp)、[NativeModelBake](../src/earth/NativeModelBake.cpp)、[voxel_assets](../lib/voxel_assets/)、[USD 桥](../lib/usd_bridge/) | 解析几何、材质和坐标，生成体素占用和外观数据。OpenUSD 按配置启用，当前验收预设关闭 |
| 地球和地形 | [EarthDataService](../include/vsgraysim/earth/EarthDataService.h)、[TiledVoxelTerrain](../src/earth/TiledVoxelTerrain.cpp)、[earth_tiles](../lib/earth_tiles/)、[NativeEarth](../lib/scene_runtime/NativeEarth.cpp) | 地形数据源、地理定位、权威地形块、显示瓦片、全球背景与局部显示。显示降级不回写物理网格 |
| 世界与编辑 | [VoxelScene](../include/vsgraysim/earth/VoxelScene.h)、[VoxelSculpt](../src/earth/VoxelSculpt.cpp)、[VoxelScenePackage](../include/vsgraysim/earth/VoxelScenePackage.h) | 管理对象、天气、海洋、版本、编辑、时间推进、检查点与工程发布 |
| 碰撞、破坏和浮力 | [VoxelDynamics](../src/earth/VoxelDynamics.cpp)、[VoxelTerrainPhysics](../src/earth/VoxelTerrainPhysics.cpp)、[VoxelFracture](../src/earth/VoxelFracture.cpp)、[VoxelBuoyancy](../src/earth/VoxelBuoyancy.cpp) | 体素占用、接触、碎块和刚体。Bullet 与当前形状、尺寸和子步设置保留。物理使用仿真数据 |
| 平台与装备 | [模型契约](../include/vsgraysim/model_sdk/SceneModel.h)、[型号包](../include/vsgraysim/model_packages/)、[运动模型](../lib/platform/)、[装备运行时](../include/vsgraysim/earth/VoxelEquipmentRuntime.h) | 型号能力、平台运动、挂载、设备时序和状态。现有型号表现仍分布在型号包、Qt 和动画目录 |
| 测量与信号 | [VoxelSensorSession](../include/vsgraysim/earth/VoxelSensorSession.h)、[原生接收器](../env_modules/src/sensor/NativeReceiver.cpp)、[传播库](../lib/radio_propagation/)、[信号处理](../src/layer3b_signal/) | 依照实际采样窗口读取世界历史和物理材质。按装备输出图像、回波或其他数据。预览图不能替代原始测量 |
| 环境与声学 | [SceneWeather](../include/vsgraysim/earth/SceneWeather.h)、[LocalCloudField](../service/LocalCloudField.h)、[VoxelOcean](../include/vsgraysim/earth/VoxelOcean.h)、[SceneAcoustics](../include/vsgraysim/earth/SceneAcoustics.h) | 运行时间驱动环境和局部云场，发布云体、波面状态和声学读数。音频设备输出留给宿主 |
| 显示发布与视口 | [NativeVoxelPublication](../include/vsgraysim/earth/NativeVoxelPublication.h)、[NativeSolidCompiler](../lib/solid_compiler/NativeSolidCompiler.cpp)、[NativeEarthViewSession](../include/vsgraysim/earth/NativeEarthViewSession.h) | 从不可变世界生成实体页、表面页和材质，针对相机选择瓦片、剖面与叠层，报告待加载状态 |
| 光照与画面 | [NativeVoxelRenderer](../include/vsgraysim/render/NativeVoxelRenderer.h)、[光照](../lib/scene_runtime/NativeVoxelLighting.cpp)、[阴影](../lib/rendering/NativeShadowPages.cpp)、[大气](../lib/scene_runtime/NativeEnvironment.cpp)、[云历史](../lib/rendering/NativeCloudTemporal.cpp)、[尾流](../lib/rendering/NativeOceanWakeField.cpp) | 原生 Vulkan 图形与计算管线，绘制实体、表面、天空、云海，输出本地窗口或离屏帧 |
| 工程、智能部署 | [ProjectManager](../include/vsgraysim/project/ProjectManager.h)、[部署计划](../lib/scene_authoring/Deployment.h)、[体素编辑适配](../lib/scene_authoring/VoxelDeploymentAdapter.h) | 工程组织、计划生成、命令校验、预览、提交和撤销。自然语言入口与引擎写操作分开 |
| 进程与数据分发 | [SimulationService](../service/SimulationService.cpp)、[VoxelEquipmentSource](../include/vsgraysim/broker/VoxelEquipmentSource.h)、[BrokerNet](../include/vsgraysim/broker/BrokerNet.h)、[IPC](../lib/ipc/) | 运行隔离、订阅需求、远程命令、实时归档和数据交付。租约与设备电源是不同状态 |
| Qt 输出与交互 | [ProductViewport](../gui/native_earth/ProductViewport.cpp)、[ProductFeatures](../gui/native_earth/ProductFeatures.cpp)、[NativeViewportOutput](../gui/viewport3d/NativeViewportOutput.cpp)、[QtVoxelSurface](../gui/viewport3d/QtVoxelSurface.cpp) | 窗口、输入、相机、ImGui、拾取、显示统计与呈现。共用渲染核心不需要知道 Qt 控件类型 |

### 需要特别区分的四组代码

- **世界、索引和显示副本。** `VoxelScene` 拥有仿真状态。[VoxelSceneGraph](../include/vsgraysim/scene_graph/VoxelSceneGraph.h) 提供差异检测、资源版本和脏块接口。当前四程序的编译索引没有独立的 `vsgraysim_voxel_scene_graph` 目标。不能把它描述为当前所有场景更新的必经入口。实际显示发布从 `NativeVoxelPublication` 和 `NativeEarthViewSession` 查起。
- **体素与绘制表达。** [NativeVoxelScene](../include/vsgraysim/render/NativeVoxelScene.h) 同时包含实体体素和表面绘制。地形、座舱、动画部件和编辑辅助面可有不同表达。零实体回退只说明该帧统计中的目标未回退。它不能证明整幅画面没有三角形。
- **编辑预览与正式碰撞。** [ProductTerrain](../gui/native_earth/ProductTerrain.cpp) 可以发布无刚体的编辑表面，拾取走表面求交。正式体素世界使用其碰撞和测量结构。材质调色、视口剖切和显示 LOD 不改变碰撞。
- **运行库与窗口 SDK。** [SimulationWindow](../src/layer5_vis/SimulationWindow.cpp) 和 [Visualizer](../src/layer5_vis/Visualizer.cpp) 支持独立窗口入口。四程序构建实际以 `vsgraysim_runtime`、原生显示与各宿主为主。底层算法不应从窗口 SDK 反向获取场景状态。

## 3. 哪些功能该放在哪个软件

| 软件 | 应用自己实现 | 调用引擎或服务完成 | 必须避免 |
|---|---|---|---|
| [场景设计](../gui/SceneDesignerWindow.cpp) | 工程列表、缩略图、场景树、拖放、属性表、选区、预览差异、冲突提示 | 地球漫游、资产导入、暂停编辑、材质赋值、撤销、保存重开、发布 | 在 UI 线程同步烘焙大型资产，用截图保存世界状态 |
| [模型特征实验室](../gui/display/VoxelEquipmentWorkbench.cpp) | 资产选择、实验配置、结果图表、对照、参数提交 | 共享模型与材质读写、体素剖切、受控光照和传感器计算 | 将显示曝光当作物理增益，未经确认覆盖正式材质。该模块建议归入设计器，现有代码跨目录 |
| [仿真主控](../gui/SimulationControlWindow.cpp) | 工程选择、运行控制、时间轴、进程监视、恢复确认、观察镜头 | 创建或连接运行、播放暂停单步、检查点、状态和进程统计 | 给已经由工作进程推进的世界再启动一个 UI 时钟 |
| [总显控](../gui/display/ControlWorkbench.cpp) | 发现与绑定、失联状态、窗口布局、三维观察、子窗口管理 | 服务发现、设备数据订阅、接收状态、断线重绑 | 把所有设备计算或重型图像处理塞进总窗口 |
| [平台和装备显控](../gui/display/) | HUD、仪表、按钮、图像色表、回波曲线、声学显示、操作反馈 | 提交型号支持的控制、获取权威回报、展示带时间的数据产品 | 点击后直接改真实姿态，重复模拟另一份设备信号 |
| [仿真服务](../service/) | API、权限边界、租约、队列、工作进程生命周期、视口限额、故障记录 | 调用共用世界、运行、测量与渲染库 | 在 HTTP 请求线程内等待整个地形构建，或把 Qt 界面作为服务启动条件 |
| [远程前端](../web/sim-console/) | 独立布局、相机输入、连接状态、解码与展示 | 按已发布能力选择图像或地球数据接口 | 再维护一套碰撞、世界时间和装备真值。本次只整理边界，保留现有 B/S 实现 |

## 4. 代码边界与后续整理

应用侧接口位于 [include/vsgraysim/engine](../include/vsgraysim/engine/)，会话、世界、设备订阅和视口实现在 [lib/engine](../lib/engine/)。现有的体素、物理、测量和 Vulkan 库继续提供具体算法。Qt、离屏宿主及后台不再直接包含仿真源 `VoxelEquipmentSource.h`。旧格式专题、部分预览及部署适配器仍会借用场景对象。

**先约束依赖，然后按模块移动文件。** 目标分层以[八个基础模块、引擎运行时和业务接入设计](engine_module_layers.md)为准。上表记录现有文件位置。下列目录表示目标所有权，每个模块可以先保留当前路径，独立声明公共头和私有实现。

```text
engine/
  core/ spatial/ task_runtime/            类型、数学和 CPU 作业
  voxel/ asset_runtime/                   体素和资源流送
  gpu_backend/ render_graph/              设备执行与图形调度
  adapters/                               按第三方实现单独构建
  runtime/
    world/ simulation/ environment/       世界、物理、环境和测量
    presentation/                         快照派生、实例、部件与挂点
    renderer/                             特性、通道、光照与输出
  sdk/                                    分能力提供本机接口和消息契约
packages/                                 地区、型号、装备和编辑工具
services/                                 会话、进程、调度、权限与分发
hosts/                                    Qt 表面、离屏输出、浏览器网关
apps/                                     设计器、仿真主控、总显控与分显控
models/                                   现有资产和地区数据
```

### 依赖方向与资源寿命

建议把应用可见的头文件和内部实现分开。应用只引用公共契约和宿主适配器，宿主把调用转给本地库或远程服务。渲染和测量分别读取世界，不能互相调用对方的窗口实现。Vulkan 执行层不包含地名、平台型号、工程路径或业务协议。用 CMake 的私有链接隔离实现依赖，并在构建中单独编译一个只包含公共头的最小客户端。

| 作用域 | 持有内容 | 换版和释放规则 |
|---|---|---|
| 工程修订 | 资产引用、锚点、初始布局、环境配方 | 发布后固定。已有运行继续使用原修订，编辑产生新修订 |
| 运行代次 | 世界、物理、时钟、事件、测量历史、云场 | 单线程提交状态，后台并行准备。恢复时重建代次绑定，不能让旧工作进程继续发布 |
| 设备 | Vulkan 设备、队列、分配器、共享几何和材质页 | 同设备按资源身份与内容版本复用。旧页不再被引用且最后一次 GPU 使用结束后回收 |
| 视口 | 相机、输出尺寸、时域历史、曝光、拾取对应帧 | 同一世界允许多个相机。跳转、窗口换版时仅重置相应历史，关闭时释放该视口的引用 |
| 客户端 | 运行控制权、设备订阅与数据队列 | 到期或主动释放时只清理本客户端。重连重新核对运行代次和能力 |

### 现有宿主的迁移检查表

下面列出宿主侧涉及的文件与核对项。跨模块实施顺序由[分层设计](engine_module_layers.md)统一约定。

| 顺序 | 从哪里拆 | 新边界和验收 |
|---|---|---|
| 1 | `ProductViewport.h` 同时声明宿主、场景功能、动画与编辑门面 | 分出场景读写、相机、拾取、叠层四类接口。先让一套无窗口测试驱动它们，保留现有 UI 信号 |
| 2 | [ProductScene](../gui/native_earth/ProductScene.cpp) 的同步导入、[ProductMotion](../gui/native_earth/ProductMotion.cpp) 中的型号判断、[ProductCockpit](../gui/native_earth/ProductCockpit.cpp) 中的表现 | 导入改成后台准备、确认版本后提交。型号包产生部件变换和挂点，Qt 保留操作控件。用一个型号检查暂停、换版、迟到回报与资源复用 |
| 3 | `vsgraysim_gui_lib` 统一承担三套窗口 | 按设计、主控、显控拆目标，共享 Qt 视口与样式。主控不再通过 GUI 大库间接编入全部面板。独立构建三个应用 |
| 4 | 工作进程内的时钟、云场与状态序列化 | 主控本机模式与服务模式已共用无窗口运行会话。继续检查进程恢复与云场换版。空视口仍可推进，暂停重复读一致，退出无孤儿进程 |
| 5 | 显示资源与设备生命周期 | 在现有发布路径内统一版本键、页预算、GPU 完成回收。验证两个视口切换、隐藏、关闭、再打开，并记录驱动销毁等待 |
| 6 | 历史工具和测试 | 逐项迁移旧参考实现和功能测试，核对资产导入和效果等价性后再删代码。保留失败记录，不以减少测试数量作为通过依据 |

### 新功能的归属示例

增加一种天气时，由环境模块给出随时间变化的状态，渲染通道消费光学参数，测量模块消费对应介质状态，设计器只提供参数和预览。增加一个型号时，从 [SceneModel](../include/vsgraysim/model_sdk/SceneModel.h)、[PlatformVisual](../include/vsgraysim/model_sdk/PlatformVisual.h)、[EquipmentVisual](../include/vsgraysim/model_sdk/EquipmentVisual.h) 和 [SoundMount](../include/vsgraysim/model_sdk/SoundMount.h) 出发，型号包给出状态、时序、局部变换和声音挂点。后续新增型号的验收条件是无需修改通用 Vulkan 渲染器或视口中的型号分支。

## 5. 现状核对和复查

2026-12-18 增加线程基础、设备身份、导航、管线缓存和编码边界检查后，关闭 VSG 与 OpenUSD 的完整产品预设通过 94 项测试。纯渲染配置另跑了基础库和管线缓存两项。以上覆盖当前实现，设计稿中的目标分层尚未全部迁移。

2026-12-18 的 [SDK 验收记录](engine_sdk.md#凯库拉验收)基于 89 项测试和四个程序的实际运行。

2026-12-17 的原生预设使用 VSG OFF、OpenUSD OFF。四个正式程序通过构建和旧符号检查，原生预设共通过 86 项。凯库拉联调记录了 256 个对象、229 个实体实例、96 个地形瓦片，主控与显控在暂停第 0 步的云场摘要相同。后台单独验证了第 0 步到第 1 步。两项验证不能外推到全部装备、所有天气或所有历史模型。显控退出曾在设备销毁处超过 25 秒，仍需专项复测。

旧问题中的 54 个失败编译单元有 53 个已从原目标图退出，材质 mip 单元改为原生数据。按同次生成的 Ninja 图扫描，另有 21 个非正式构建目标的 36 个编译单元直接引用旧 VSG 类型或头文件，包含旧测试和传感器参考实现。仓库外归档见[移除记录](migration/retired-graphics-location.json)。这组数字描述不同范围，不能据此宣称全仓编译通过、所有旧功能迁移完毕。

```sh
cmake --preset no-vsg-product
cmake --build --preset no-vsg-product
cmake --build --preset no-vsg-contracts
ctest --preset no-vsg-contracts
python3 tools/migration/native_product_map.py --check
```

实际运行验收使用 [Qt 三程序脚本](../tests/native_product_views.py) 与 [服务端脚本](../tests/native_kaikoura_service.py)。前者要求真实图形会话，后者需要可用的 Vulkan 设备。构建图变化后运行 `python3 tools/migration/native_product_map.py` 重新生成索引，再检查变更的依赖是否合理。
