# 体素引擎模块分层与业务接入设计

2026-12-19 实现与目标分层 · [现有源码与进程](engine_architecture.md) · [四程序构建索引](engine_product_sources.md) · [当前 SDK](engine_sdk.md) · [当前服务接口](engine_service_interfaces.md)

本文约定系统怎么拆、谁可以改数据、模块之间传什么。下文标为“目标”的库名和接口是设计提案。当前入口以源文件、构建索引和 SDK 为准。Core、Spatial、TaskRuntime 已按 P0 拆分。P0.4～P0.7 新增 [ProcessRuntime 和 ResourceScheduler](engine_process_runtime.md)。P1 已接入 [体素核心库](engine_p1.md)，P2 已接入 [资产运行库](engine_p2.md)，P3 已接入 [Vulkan 设备与物理页](engine_p3.md)，P4 已接入 [独立帧图与多视口交付](engine_p4.md)，P5 已接入 [多视口计算与执行](engine_p5.md)。详见 [独立构建、上层接入与运行约束](engine_p0.md)。

## 代码进度与下一批边界

以独立配置、编译、运行测试、安装并由外部 CMake 项目链接作为基础 SDK 的验收口径。按最初的八项划分，Core、Spatial、TaskRuntime、Voxel、AssetRuntime、GpuBackend、RenderGraph 七项已具备上述边界。进程与节点调度又单独交付了两个库。[独立验收脚本](../lib/foundation/tests/check_standalone.cmake) 会逐库验证基础包的八个 CPU 模块，并另装场景准备包，用外部项目各自链接。GpuBackend 和 RenderGraph 可分别按 [P3](engine_p3.md) 和 [P4](engine_p4.md) 独立验收。各模块已有的上层调用迁移程度另计。

| 模块 | 当前构建边界 | 仍需收归的职责 |
|---|---|---|
| Core、Spatial、TaskRuntime | 三个 C++17 头文件目标，见 [P0](engine_p0.md) | 逐步替换上层重复的工具实现，保留已有调用入口 |
| ProcessRuntime、ResourceScheduler | 两个 Linux 静态库，见 [进程与调度](engine_process_runtime.md) | 宿主负责场景分组和进程协议，交互优先级和合帧窗口由 ViewRuntime 决定 |
| Voxel | [CPU 体素核心](../lib/voxel/CMakeLists.txt) 独立构建，场景、地形、断裂、材质和场景索引已接入 | [领域适配](../lib/voxel_earth/CMakeLists.txt) 仍持有世界对象、物理求解和派生表面，后续按资源版本增量重建 |
| AssetRuntime | [独立 CPU 库](../lib/asset_runtime/CMakeLists.txt) 管理版本、分块、并发合并、异步预取、驻留和碎块名额 | 其他格式的外部依赖跟踪，进一步统一外部资源版本来源 |
| GpuBackend | [独立 GPU 库](../lib/voxel_vulkan/CMakeLists.txt) 管理设备、队列、页版本、动态预算、帧完成和跨进程 FD | 上传、驻留和提交仍有部分在 NativeVoxelRenderer 内，需收窄公开设备边界 |
| RenderGraph | [独立帧图库](../lib/render_graph/CMakeLists.txt) 已接入原生渲染器 | 逻辑资源和依赖编译可独立测试，执行后端消费屏障和队列计划 |
| WorldRuntime | [业务和仿真发布库](../lib/world_runtime/CMakeLists.txt) 统一场景快照、平台、表现与装备读数 | TimingBus 管时间，领域层求解，观察者固定同一发布，见 [工作流](engine_world_runtime.md) |
| ViewRuntime | [C++17 调度库](../lib/view_runtime/CMakeLists.txt) 负责视口仲裁、合帧候选、地形页请求去重 | 宿主维护连接、计时器和输入，渲染端复核快照与相机 |
| SceneRuntime | [C++20 场景准备库](../lib/scene_runtime/CMakeLists.txt) 负责查询、地球层级、场景快照、环境、植被和光照准备 | 世界更新和物理求解留在领域层，Vulkan 提交留在执行层 |
| LandscapeRuntime | [区域图层](../include/vsgraysim/nature/Landscape.h) 管理地表、水域、植被的空间查询、预览、提交和撤销 | 导出为 VoxelEngine::Landscape，提供不可变页面输入 |
| NatureRuntime | [自然环境响应](engine_nature.md) 将天气、时间和水流转换成地表、植被和水体的着色参数 | 随场景 SDK 安装，物理场和测量材料仍由仿真提供 |
| WaterRuntime | [水面响应与交互](engine_nature.md#水体和交互) 独立计算波谱衰减、流动、入水波包和泡沫。SDK 对外提供入水事件 | Vulkan 处理水面光学和破浪。多水域同屏需要按位置绑定水位与流速页 |
| TerrainStream | [地形流送](../lib/terrain_stream/CMakeLists.txt) 验证影像层级、植被、边界和采样坐标，按视口需求准备页 | CPU 调度和解码，GPU 上传留给执行器 |
| SolidCompiler 与 ScenePublication | [体素页编译](../lib/solid_compiler/CMakeLists.txt) 与 [场景发布](../lib/scene_publication/CMakeLists.txt) | 前者处理体素数据，后者将领域快照、地球和模型组装为场景 |
| Adapters | [按需声明依赖](../lib/adapters/Dependencies.cmake)，地形导出、物理、地理栅格、模型和 USD 导入分别绑定其 SDK | 第三方库的发现与版本选择仍由项目配置负责。旧参考测试的图形依赖需要单独迁移 |

### 已接入的模块

1. **数据与查询。** 独立 SDK 支持稀疏占用、材质索引、精确查询、六邻接与断键分块。[P1 验收记录](engine_p1.md) 包含测试和性能口径。
2. **世界发布。** 当前场景复用版本推进、准备回调和环形历史。对象变更由场景索引按需比较，脏列从两版占用直接求差。对象表本身仍由领域层复制。
3. **物理与测量。** 凯库拉已核对查询、材质、单步、毁伤及失败回滚。编排对象和分离碎块各有 256 个名额，总体素与网格上限保持不变。
4. **P2 资源。** [凯库拉验收](engine_p2.md) 包括全场景断裂后的增量发布、分块包重开和双视口。缓存按进程持有 CPU 页，外部持有的版本可以继续使用。
5. **P3 GPU 生命周期。** [设备与页验收](engine_p3.md) 包括增量上传、跨进程读取、动态预算、双视口交付和异常恢复。
6. **P4 帧图与多视口。** [帧图验收](engine_p4.md) 包括逻辑通道、Vulkan 屏障、传输队列、临时附件复用和相同视角一次计算多路输出。
7. **P5 场景准备与视口执行。** [多视口执行](engine_p5.md) 将共享的世界空间计算与各相机自己的反馈分开。模型页和场景发布直接使用场景准备库。需要出图的视口、模型工作台和渲染入口显式链接 Vulkan 执行器。

### 独立接入

只做多路调度时安装 VoxelFoundation，使用 `vsgraysim::view_runtime`。若还要准备地形、光照与场景，单独构建以下包即可，它会同时安装基础包。

```sh
cmake -S lib/scene_runtime -B build/scene-sdk -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF
cmake --build build/scene-sdk
cmake --install build/scene-sdk --prefix "$PWD/build/scene-install"
```

外部项目用 `CMAKE_PREFIX_PATH` 指向安装前缀，然后按需选择目标。

```cmake
find_package(VoxelSceneRuntime CONFIG REQUIRED)
target_link_libraries(scene_client PRIVATE vsgraysim::scene_runtime)
# 只做射线查询时可以单独链接 vsgraysim::query
```

场景准备包不创建 Vulkan 设备，不链接窗口、编码或导入 SDK。场景准备、体素页编译、场景发布、地形流送和自然环境响应已拆到独立源码目录。Vulkan 执行留在 lib/rendering。两个视口必须在同一准备线程中依次使用同一个地形组。禁止共享不同机位的屏幕历史、拾取结果和深度。发布同一个快照时，只有相机、自然环境配置和输出条件也匹配才能复用最终图像。

## 1. 核心决策

1. **一个运行代次只有一个世界写入方。** 工程修订、暂停编辑世界、运行世界分别拥有自己的版本。编辑同一工程的多人通过带基准版本的事务提交。运行中的场景固定在发布修订，除非显式执行允许的运行命令。
2. **分开世界、表现和渲染。** 世界保存可复现的事实。表现把事实解释成部件、挂点和可见特效。渲染根据相机、画质预算生成像素。一份世界可以有零个或多个视口。
3. **八个基础模块按依赖组合。** CPU 世界运行不需要创建窗口或图形设备。确需 GPU 的物理或传感器任务可单独请求计算设备。图形任务和仿真任务不能互相推进时间。
4. **业务通过接口提供内容。** 车型、传感器型号、地区配方和面板属于型号包或应用。体素、光照、材质、可见性和图形后端只理解通用数据。
5. **桌面与远程共用视口语义。** 本机可直接呈现，远程由离屏宿主编码。像素、可复现命令、测量数据各走自己的交付路径。

## 2. 分层与依赖

下图为目标代码依赖，箭头指向被使用的接口。业务包实现引擎声明的扩展接口，程序入口装配具体实现。后面的时序图单独描述运行时数据方向。

```mermaid
flowchart TB
  Apps["L6 应用和宿主<br/>Qt · 浏览器网关 · 后台工作进程"] --> SDK["L5 SDK 与服务契约"]
  Apps --> Packs["L4 地区、平台、装备与工具包"]
  Packs --> Ports["L3 扩展接口<br/>场景规则 · 表现采样 · 渲染特性"]
  SDK --> Runtime["L3 引擎运行时<br/>World · Simulation · Presentation · Renderer"]
  Runtime --> Ports
  Runtime --> V["L2 Voxel"]
  Runtime --> A["L2 AssetRuntime"]
  Runtime --> R["L2 RenderGraph"]
  Runtime --> T["L1 TaskRuntime"]
  Apps --> Scheduler["L1 ResourceScheduler"]
  Scheduler --> Proc["L1 ProcessRuntime"]
  Apps --> Proc
  V --> S["L1 Spatial"]
  A --> T
  R --> G["L1 GpuBackend 公共契约"]
  S --> C["L0 Core"]
  T --> C
  G --> C
  Apps --> D["横向 Adapters<br/>按宿主选择实现"]
  D --> Ports
  D --> A
```

| 层 | 负责回答的问题 | 输出 |
|---|---|---|
| L0 基础约定 | 这个对象是谁，失败如何报告，数据活多久 | 稳定类型、错误、配置、内存与诊断接口 |
| L1 通用执行能力 | 在哪里算、什么时候算、交给哪块设备 | 空间变换与查询、CPU 作业、工作进程、节点预算、设备与完成信号 |
| L2 通用数据与帧组织 | 体素如何存、资产如何抵达、帧如何执行 | 只读块和变更集、页引用、编译后的帧计划 |
| L3 引擎运行时 | 怎样组成可编辑、可推演、可显示的世界 | 世界快照、环境场、测量、表现数据、视口输出 |
| L4 业务包 | 某个型号、场景或工具有什么特殊规则 | 配方、行为、部件姿态、特效参数和工具命令 |
| L5 SDK 与服务 | 如何打开世界、发命令、订阅、开视口 | 本机类型化接口、远程消息、能力协商 |
| L6 应用与宿主 | 如何交互、部署、授权、呈现 | 设计器、仿真主控、显控、浏览器网关与业务恢复授权 |

L4 与 L5 都依赖 L3 的契约。L5 不编入每个型号的实现，L4 不通过 HTTP 调自己的引擎。Adapters 跨层分布，图中只画了典型接口。具体库分别链接它所实现的接口和对应第三方库。

## 3. 基础模块

| 目标模块 | 模块内部划分和所有权 | 明确禁止 | 当前可复用入口 |
|---|---|---|---|
| **Core** | 强类型 ID、版本、单位、时间值、错误码和上下文、结构化日志、只读配置、CPU 分配器、临时内存、性能计数 | 引入 Qt、Vulkan、业务对象、进程级可变场景单例 | [ObjectId](../lib/core/include/vsgraysim/core/ObjectId.h)、[Time](../lib/core/include/vsgraysim/core/Time.h)、[DeviceId](../lib/core/include/vsgraysim/core/DeviceId.h) |
| **Spatial** | 向量、矩阵、四元数、坐标系、地固和局部变换、相机射线、包围体、空间索引和候选查询 | 读取资产文件、决定材料、决定业务命中 | [NativeGeodesy](../lib/spatial/include/vsgraysim/spatial/Geodesy.h)、[NativeNavigation](../lib/spatial/include/vsgraysim/spatial/Navigation.h)、[显示空间索引](../lib/rendering/NativeVoxelSpatialIndex.h) |
| **Voxel** | 占用、稀疏块、物理材料分区、形变与断裂规则、块修订、精确格内查询、变更集 | 持有相机或 GPU 缓冲，用显示 LOD 改写碰撞 | [体素域构建](../lib/voxel_earth/CMakeLists.txt)、[体素编解码](../src/earth/VoxelVolumeCodec.cpp)、[断裂](../src/earth/VoxelFracture.cpp)、[查询](../lib/scene_runtime/NativeVoxelQuery.cpp) |
| **ProcessRuntime** | 子进程控制、共享内存、心跳与重试、主机资源凭据 | 决定业务操作能否重放 |
| **ResourceScheduler** | 并发准入、压力采样与自适应帧间隔 | 修改世界时钟与碰撞精度 |
| **TaskRuntime** | CPU 作业、依赖图、优先级、公平调度、并发和内存预算、取消、失败传播、完成通知 | 修改已发布世界、把业务时间等同于线程时间、占着工作线程等待同池的排队任务 | [TaskExecutor](../lib/task_runtime/include/vsgraysim/task_runtime/TaskExecutor.h)、[场景调度策略](../include/vsgraysim/earth/SceneTasks.h)、[渲染调度策略](../include/vsgraysim/render/VoxelTaskScheduler.h) |
| **AssetRuntime** | 资产目录、内容键、块索引、压缩、异步读取、解码去重、CPU 缓存、驻留优先级、上传请求 | 持有物理世界真值、自行提交 Vulkan 命令、把 GPU 未完成的资源当作可用 | [资产流](../lib/voxel_assets/AssetStream.h)、[资产页](../lib/voxel_assets/NativeAssetPages.h)、[地形页](../src/earth/VoxelTerrainPages.cpp) |
| **GpuBackend** | 物理设备身份、逻辑设备、显存与页池、管线缓存、队列、上传、同步、时间戳、延迟释放 | 解析工程、决定树种或型号、直接调用窗口控件 | [设备](../lib/voxel_vulkan/VoxelDeviceContext.h)、[分配器](../lib/voxel_vulkan/VoxelGpuAllocator.h)、[帧上下文](../lib/voxel_vulkan/VoxelFrameContext.h)、[管线缓存](../lib/voxel_vulkan/VulkanPipelineCache.cpp) |
| **RenderGraph** | 逻辑资源、读写声明、依赖分析、无效通道裁剪、临时资源复用、跨队列屏障计划、输出绑定 | 选择平台业务、持有永久世界、把每个视口的历史混在一起 | [NativeFrameGraph](../include/vsgraysim/render/NativeFrameGraph.h)、[帧资源计划](../include/vsgraysim/render/FrameImagePlan.h)、[提交](../lib/render_graph/VulkanFrameSubmission.cpp) |
| **Adapters** | 每种外部实现单独构建。Bullet 实现刚体端口，USD 实现交换和分层编辑，Assimp 实现模型输入，GDAL/PROJ 实现栅格与坐标服务，NVENC 实现编码 | 建立一个链接全部三方库的公共大库，向业务返回第三方裸指针 | [物理构建](../cmake/NativePhysics.cmake)、[USD](../lib/usd_bridge/)、[模型读取](../src/earth/NativeModelSource.cpp)、[地球数据](../src/earth/EarthDataService.cpp)、[编码](../lib/engine/NvencAvc.cpp) |

### 当前实现与目标之间的缺口

| 现有情况 | 建议的边界处理 |
|---|---|
| [主工程](../CMakeLists.txt) 的 `vsgraysim_common` 公开链接 Vulkan、CUDA、Bullet、Zlib 等。现有 `include/vsgraysim/core` 还放着设备、波段和模型类型 | 新基础目标不继承这个集合。算法按实际需要私有链接。传感器、模型、天气类型分别归属对应领域 |
| [foundation](../lib/foundation/CMakeLists.txt) 已提供通用线程执行器与设备标识。[simcore](../lib/simcore/CMakeLists.txt) 同时包含数学、时基、物理和传感器状态 | 保留现有接口过渡。将通用类型、数学与领域状态分开导出，避免只想做坐标变换的工具依赖整个仿真 |
| SceneTasks 负责一次载入，VoxelTaskScheduler 负责进程内渲染准备，两者共用执行器实现 | 不合并为全局单队列。补上层任务依赖、取消、安全点、成本估算和跨池总预算。帧关键上传优先，后台解码保留最低进度 |
| 体素域同时编入导入、事务、刚体、环境和 USD 编辑，渲染实现包含帧图、场景提取、通道和部分资源管理 | 以头文件暴露类型与链接依赖为拆分依据。先抽独立查询和变更集，再分离资产来源、物理桥、显示发布和通道 |
| [发行视口接口](../include/vsgraysim/engine/ViewService.h) 已隔离 Vulkan，原生宿主保留独立适配器 | 本机宿主扩展保留设备接入。通用客户端只关心相机、视口、输出、帧标识、操作结果和错误 |

### 最容易划错的接口

- **空间查找与体素命中。** Spatial 计算候选区间和坐标变换，Voxel 在指定版本的块中判断占用。物理查询返回接触点与材料，显示查询可看剖切盖面和外观细节。一个像素被选中不能自动构成碰撞。
- **内存与资产。** Core 负责 CPU 内存规则，AssetRuntime 拥有可重建的内容页及驻留意图，GpuBackend 拥有实际设备分配与完成时间线，RenderGraph 仅声明本帧使用范围。体素物理块由世界引用，显示页淘汰不能卸掉仍被仿真使用的块。
- **任务图与帧图。** CPU 图组织读取、解码、生成、发布。GPU 图组织上传、遮挡、光照、合成和输出。通过上传票据和完成值连接。禁止每帧在 CPU 上等待 GPU 全部空闲。
- **数学与地理。** 保持 GLM 作为本地数学实现，空间接口注明经纬度单位、垂直基准、坐标框架和轴向。ECEF 使用双精度米，局部场景沿用东、上、南约定，提交时才转相机相对浮点数。投影转换适配器只处理来源差异。
- **时间与版本。** Core 定义时间和序号，仿真持有固定步进时钟，视口有独立帧号，装备有采样窗口。暂停时相机移动只增加相机和帧序号。异步任务完成不能推进仿真。

## 4. 业务场景、业务三维、业务渲染

以凯库拉港岸附近放置一辆车和一艘船为例。下面的行为是设计用例，不表示样板已包含所有对象。

| 业务环节 | 谁写、读什么 | 产生什么 | 调用哪些引擎能力 |
|---|---|---|---|
| 场景设计 | 工程编辑会话读取已发布工程、地形和模型目录 | 对象、地理位置、轨迹、天气、水域、挂载及材质编辑事务 | Project、World、Spatial、Voxel、AssetRuntime |
| 仿真场景 | 每个运行代次的唯一写入方读取控制、时间和上一步状态 | 车体位置、轮速、船姿、接触、环境场和事件 | Simulation、World、物理端口、环境与任务调度 |
| 业务三维表现 | 型号包读取同一快照及允许的表现采样时间 | 车轮和门的局部变换、船尾扰动源、传感器视锥、声音挂点 | [IPlatformVisual](../include/vsgraysim/model_sdk/PlatformVisual.h)、[IEquipmentVisual](../include/vsgraysim/model_sdk/EquipmentVisual.h)、[SoundMount](../include/vsgraysim/model_sdk/SoundMount.h) |
| 业务渲染特性 | 地球、植被、水体、体积介质、目标和叠层模块读取表现数据和相机 | 可见实例、材质引用、页需求、光照输入、通道及资源声明 | 发布、Spatial、AssetRuntime、RenderGraph |
| 通用渲染与输出 | 每个视口读取显示发布和已就绪页 | HDR、深度、运动、对象标识、最终颜色与帧凭据 | GpuBackend、RenderGraph、窗口或编码适配器 |
| 传感器与声音 | 独立订阅同一世界版本及必要历史 | 原始测量产品、声音采样与读数 | 物理材质、环境场、精确查询、计算后端，独立于 UI 帧率 |

**一个功能通常纵跨多层。** 船尾水花的位置由船型挂点和当前姿态决定。影响浮力或测量的水场由仿真提交。只影响观看的泡沫、反光和细小飞溅由水体渲染特性生成。帧图只知道要读取哪一张水场、深度和光照，后端只知道资源与命令。关闭所有窗口后，已启动运行仍按仿真规则推进。

### 地形、植被、水体和装备如何接入

| 功能 | 场景与仿真负责 | 业务三维提供 | 渲染特性负责 |
|---|---|---|---|
| 地球、精细地形、建筑 | 锚点、测绘来源、高程、占用与建筑实例，局部编辑写入块修订 | 选区、建筑部件、材料绑定和编辑预览 | 瓦片选择、地表分层、远近衔接、建筑投影和剖面 |
| 草地、灌丛、树木 | 区域掩膜、种类、密度、种子、排除区，区分参与物理与纯装饰实例 | 稳定实例身份、风场采样位置、树冠或叶簇参数 | 近景叶片和背光、中景簇、远景覆盖，按视口裁剪和流送 |
| 河流、海面、船 | 河网、水位、流向、波场、浮力和船体姿态 | 船侧与桨后扰动源、岸线和各水体的参数 | 水面求交、反射、折射、岸边过渡、泡沫与水下合成 |
| 天空、云、雨雪 | UTC、太阳月亮、气象及可测量的介质状态 | 云体及风场的时空采样、降水区域和表面状态引用 | 大气积分、云影、历史重投影、雨雪细节、湿地与积雪着色 |
| 平台、装备和座舱 | 运动、挂载、开关、设备工作状态和实际测量 | 动画关节、旋转天线、视锥、轨迹、仪表绑定和声源 | 实例、透明叠层、可见性、深度关系、相机输出。二维仪表交互归宿主 |

以地形笔刷为例，工具先在指定快照生成预览，记录受影响块。确认时校验基准修订、占用与材料，原子提交后才更新物理索引、传感器表示及派生显示页。撤销生成新修订，不能让迟到的异步页覆盖撤销结果。仅改外观时跳过碰撞重建。材料同时影响物理或测量时，事务必须明确列出对应通道。

### 四种“场景”各自保留什么

| 数据 | 所有者 | 生存期与复用 |
|---|---|---|
| 工程定义 | Project 与编辑会话 | 持久保存资产引用、分层修改、参数和初始条件。撤销针对事务 |
| 权威世界 | World 与 Simulation | 按运行代次发布不可变快照。物理、传感器和表现共读 |
| 显示发布 | Presentation | 从快照派生对象变更、页面、材料及挂点。相同内容跨相机复用，更新仅影响脏区 |
| 视口帧 | ViewSession | 相机相关的可见集、LOD、曝光、时域历史、剖切和拾取。按视口隔离，过期可丢弃 |

现有 [VoxelScene](../include/vsgraysim/earth/VoxelScene.h) 是世界入口。[VoxelSceneGraph](../include/vsgraysim/scene_graph/VoxelSceneGraph.h) 有差异和资源接口，当前构建索引未显示它是四程序的必经入口。目标是让它维护世界的派生索引和变更集，由 [NativeVoxelPublication](../lib/scene_publication/NativeVoxelPublication.cpp) 消费。避免再造一份能独立修改对象状态的场景树。

## 5. 单帧与异步资源交接

```mermaid
sequenceDiagram
  participant App as 应用或服务
  participant W as 世界唯一写入方
  participant P as 表现与显示发布
  participant A as 资产流送
  participant V as 视口与帧图
  participant G as GPU 后端
  App->>W: 命令和期望版本
  W->>W: 校验、推进或编辑、提交
  W-->>P: 快照和脏块集合
  P->>A: 请求内容页与优先级
  P-->>V: 实例、材料、挂点和已就绪页
  App->>V: 相机状态和输入序号
  V->>G: 本帧计划与可用资源
  A->>G: 经上传接口提交新版本
  G-->>A: 上传完成值
  A-->>V: 下一帧可选的新页
  G-->>App: 画面和帧凭据
  App->>V: 按已显示帧拾取
  V-->>App: 对象、体素坐标或已过期
```

| 标识约定（目标） | 最少信息 | 约束 |
|---|---|---|
| 世界版本 | 工程修订、运行代次、tick、场景修订、内容修订 | 同一 tick 可有多个编辑版本，不用 tick 代替内容版本 |
| 资源键 | 资产内容摘要、块或页、数据用途、LOD、内容版本、格式 | 位姿不进入几何键。颜色空间和通道用途进入纹理键。实例独有改动带独立身份 |
| 驻留键 | 资源键、逻辑设备实例、设备代次 | 物理 UUID 用于匹配设备，两个进程同 UUID 也不能直接共享句柄 |
| 帧凭据 | 世界版本、视口及其代次、相机序号、已显示帧序号、渲染尺寸 | 拾取按实际显示帧解算。丢弃旧代次结果，不能悄悄改查最新相机 |
| 任务凭据 | 所属世界、任务输入版本、优先级、预算、取消令牌 | 取消未提交任务，已提交 GPU 工作按完成值回收。迟到结果须重新校验版本 |

静态页按内容去重。运行时上传经历“请求 → 解码 → 待上传 → GPU 在途 → 可发布 → 驻留 → 退出使用 → 回收”。只有几何、材质和描述符满足同一版本要求才在帧边界换版。显示页未到可以沿用相容的旧版本或粗层级，权威数据缺失时明确返回未就绪，不能用粗页代做精确测量。

## 6. 应用接口和部署

| 接入方式 | 应用持有 | 引擎或服务持有 |
|---|---|---|
| 桌面 Qt | 窗口、输入、工具、面板、菜单、系统音频输出 | 本机视口和呈现适配器。通过 SDK 绑定工程或运行快照 |
| 浏览器 | 透明界面、输入合并、解码、展示、重连 | 会话、授权、离屏视口、编码、输入确认和帧引用 |
| 后台仿真 | 调度、隔离、运行策略、租约和持久化 | 世界、时钟、物理、环境、测量与版本发布 |
| 后续其他语言 | 业务 UI 和本地事件循环 | 复用远程协议，或通过后续版本化 C ABI 使用不透明句柄 |

- **控制**采用可靠有序的命令和回执。编辑、单步、保存、装备控制都要能定位到运行代次。相机连续运动只保留最新完整姿态。
- **画面**由视口输出适配。当前远程地球可请求 H.264，浏览器使用 WebCodecs。已有路径仍含主机读回和 HTTP 分段，兼容客户端及部分模型预览保留 JPEG。后续设备侧直接编码和实时媒体传输可以替换输出，不影响命令与拾取。
- **测量**按装备、采样序号、采样时间和世界版本订阅。可显示预览，但原始数据必须独立交付，禁止从视频反推测量值。
- **进程**按运行故障域和设备容量隔离。多客户端可共看一个运行。服务端兼容的地球视口由[共享 GPU 进程](engine_gpu_sharing.md)复用页和队列，不同相机保留独立历史及编码进程。独立 Qt 交换链、模型工作台和测量预览保持隔离。

### 建议保留和收窄的接口

| 现有入口 | 目标边界 |
|---|---|
| [IWorldSession](../include/vsgraysim/engine/World.h) | 保留只读、编辑、跟随三种能力。逐步替换 `localScene()` 借用指针和通用 JSON 编辑入口，外部只持会话句柄与类型化事务 |
| [IRunService](../include/vsgraysim/engine/Runtime.h) | 控制与设备、诊断可独立授权。应用提交命令，运行线程在指定步执行 |
| [IViewService](../include/vsgraysim/adapters/NativeViewService.h) | 内部适配器保留准备、呈现、离屏和拾取。外部应用通过 [发行 SDK](engine_distribution.md) 使用不透明视口 |
| [ILandscapeTool](../include/vsgraysim/engine/World.h) | 地形、植被、水体工具走预览、校验、提交、撤销。预览过程中不得直接修改运行世界 |
| [IVideoEncoder](../include/vsgraysim/engine/VideoEncoder.h) | 编码插件与 Qt 控件、场景和渲染通道解耦。后续支持设备图像输入和完成票据 |

## 7. 建议迁移顺序与评审点

| 顺序 | 先做的边界 | 通过条件 |
|---|---|---|
| 1 | Core、Spatial、TaskRuntime 的公共契约和独立构建 | 小程序能仅依赖所需库，跑坐标往返、类型与版本、嵌套任务、取消和预算测试，无 Qt、Vulkan、CUDA 或 Bullet 传递依赖 |
| 2 | Voxel、World 和仿真适配器 | 无窗口加载、编辑、保存重开、暂停和单步。碰撞、断裂及传感器沿用原精度并通过回归 |
| 3 | AssetRuntime 与 GpuBackend 上传和回收边界 | 凯库拉纯运动零几何重传，局部编辑只换脏页。两个视口关闭一个不影响另一个，设备完成后回收 |
| 4 | Presentation、业务三维和业务渲染特性 | 同型号在 Qt 与离屏同一 tick 具有相同部件姿态和挂点。加型号不改通用渲染器 |
| 5 | RenderGraph 与通道拆分 | 逐通道验证 HDR、深度、运动、阴影、云水合成和最终输出。图中可见资源依赖、队列与耗时 |
| 6 | SDK、桌面和远程宿主 | 核对同帧拾取、断线重连、并行视口、失效代次和独立设备数据。分别测首次编译、热启动、GPU、读回、编码、输入到显示的 P50/P95/P99 |

**建议本轮先确认三件事。** 世界数据按运行代次单写，型号包只通过行为与表现接口扩展，应用只依赖 SDK 和宿主接口。先在现有工程逐库收窄依赖，保留已有数学、体素、物理和渲染实现。待接口清晰后再搬目录。

凯库拉作为唯一地区样板，入口为 [精细地形](../models/Terrain/Regions/kaikoura/semantic/roam.json) 和 [编辑场景](../models/Terrain/Regions/kaikoura/semantic/detail.vscene.json)。5 cm 正射影像、1 m 裸地 DTM 与配置的 5 m 单元分别记录。此设计没有改变碰撞、破坏或测量精度。
