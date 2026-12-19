# 引擎如何向上层提供服务

[架构和软件分工](engine_architecture.md) · [四程序源文件](engine_product_sources.md) · [服务路由实现](../service/SimulationService.cpp) · [凯库拉调用样例](../tests/native_kaikoura_service.py)

本文区分三种接口。进程内的 C++ API 可以持有只读快照。跨进程的运行和控制使用会话、命令、归档和数据订阅。第 4 节列出已落地的 [引擎 SDK](engine_sdk.md)，下层接口保留给引擎实现和迁移适配器。

## 1. 现有 C++ 服务

| 服务与入口 | 调用者和输入 | 输出与约束 |
|---|---|---|
| [工程包](../include/vsgraysim/earth/VoxelScenePackage.h) | 工程管理器调用 `inspect`、`resolveResource`、`checkpoint`、`save` | `.vsimscene` 包含版本清单和不可变压缩数据。`terrainPagesAsync` 按局部 XZ 范围请求页，调用者负责覆盖物理、测量和边界采样所需范围 |
| [模型源](../src/earth/NativeModelSource.cpp)与[烘焙](../src/earth/NativeModelBake.cpp) | 设计器提交模型、坐标变换、材质和体素化参数 | 返回可用于构建体素的几何和材料。旧格式先找在原文件名后追加的 `.native.glb`、`.native.gltf` 或 `.native.obj`，旧 OBJ 缓存可校验清单后回源。缺失关联资产时应提示转换，不能按相似文件名猜测 |
| [打开与准备](../include/vsgraysim/earth/VoxelScene.h) | `VoxelScene::open` 或 `load`。大型输入走 `prepareFileAsync` 或 `prepareImportAsync` | 前者异步返回文档，后者异步返回候选快照。保留准备对象直到完成，析构会请求取消。异步任务不能直接替换正在使用的世界 |
| [编辑事务](../include/vsgraysim/earth/VoxelScene.h) | 场景所有线程在暂停时调用 `edit`、`importPrepared`、`restoreAuthored`，分别附带预期版本 | 支持占用、布尔、显示材质、传感器材质等编辑。发布参与者只准备资源，看到已提交的 `revision` 后再挂载。准备失败保留原世界和原事件 |
| [智能部署](../lib/scene_authoring/VoxelDeploymentAdapter.h) | 设计器以 `context` 生成输入，规划器生成计划，`stage` 检查计划与工程 | 预览通过后 `commit`，保留 `Undo` 供 `undo`。手工编辑和文字部署走同一写入入口 |
| [世界读取与推进](../include/vsgraysim/earth/VoxelScene.h) | 读取方经 `VoxelSceneReader` 调用 `snapshot`、`sample`、`history`。运行所有者调用 `schedule`、`cancel`、`advanceTo` | 读者持有不可变快照。推进输入为绝对仿真秒和步数预算，返回已推进步数、欠步、事件、碰撞刷新与浮力耗时。应按实际完成的步数报告状态 |
| [局部云](../service/LocalCloudField.h)与[云场发布](../include/vsgraysim/render/PublishedCloudVolume.h) | 世界推进驱动 `advance`，完成后 `publish` | 光学输入带 `generation`、`fieldTick`、`revision`、`sha256`。云场可有独立更新频率，比较时核对发布版本，不能只看屏幕帧号 |
| [平台与装备](../include/vsgraysim/model_sdk/SceneModel.h) | 型号运行接口提供采样与时序，表现接口读取状态 | 平台位姿、部件变换、传感器方向、声源挂点和操作回报按同一时基解释。型号的运动状态归运行方，视口只维护相机和表现历史 |
| [装备运行](../include/vsgraysim/earth/VoxelEquipmentRuntime.h)与[采样](../include/vsgraysim/earth/VoxelSensorSession.h) | 世界先推进一次，再调 `advanceMeasurements`。采样会话按曝光或相干积累窗口读取历史 | 发布带测量时间的结果。监控 `rejectedSceneWindows()`，历史不足或拓扑不连续时不能拿新帧冒充旧数据 |
| [声音传播](../include/vsgraysim/earth/SceneAcoustics.h) | `ingest` 接受世界和表现数据，`listen` 接收听者位置等参数 | 返回声学路径和读数。监听位置、扬声器增益及静音由宿主管理，静音不修改物理声源 |
| [显示发布](../include/vsgraysim/earth/NativeVoxelPublication.h) | `update` 接收快照与选中实体信息，`stats` 查询统计 | 从世界构建可复用的显示数据。只改变观察相机时，业务层无需重新导入模型 |
| [地球视口](../include/vsgraysim/earth/NativeEarthViewSession.h) | `configure` 配置全球目录和环境，`prepare` 接收快照、相机、剖切与叠层 | 返回 `scene`、`view`、`drawable`、`pendingTiles`、`terrainError`、`solidFallbackObjects`。这些字段分别决定是否绘制、是否继续请求瓦片、是否告警 |
| [渲染与输出](../include/vsgraysim/render/NativeVoxelRenderer.h) | 渲染线程使用 `render` 或 `enqueue` 加 `tryCollect`、`collectFor`、`collect`。窗口输出走 `present` | 每次异步提交最终都要收回。`displayCompletion` 可供显示提前消费，不能代替 `collect`。映射帧持有读回资源，长时间缓存截图应先复制再释放 |
| [实时归档](../include/vsgraysim/earth/VoxelLiveArchive.h)与[数据分发](../include/vsgraysim/broker/BrokerNet.h) | 工作进程写入发布，接收侧读归档并维护设备订阅 | 实时归档用于运行同步，检查点用于恢复，`.vxdraw` 用于显示。三者不能互相当作存档 |

### 版本、坐标和选取

- 工程修订标识保存或发布的配置。`run_id` 标识一次运行，`generation_id` 区分工作进程代次。切换工程或代次后，应拒绝旧命令、旧帧及旧选择回调。
- `tick` 标识固定步，默认步长 0.02 秒，实际读取 `fixedStep`。插值测量使用 `timeSeconds()` 返回的采样时间。暂停编辑可以保持同一个 tick 并改变 `revision`。`contentRevision` 和对象资源版本供增量更新使用。不要以 tick 作为唯一缓存键。
- 地球相机默认使用地固坐标，眼点和目标点单位为米，向上向量为单位方向，垂直视场为弧度。局部世界按东、上、南解释，局部云体按东、上、北解释。两者经地理锚点和明确轴向转换，避免云场南北翻转。地理相机还支持日期平赤道坐标系。
- 显示拾取用 `pickNativeEarthSolid` 和**实际显示帧对应的相机**，必要时按该帧对象表还原对象。编辑命中可用 `pickVoxelSurfaceCell` 定位格子。世界查询用 `raycast`，刚体查询用 `rigidRaycast`。视口剖切、透明像素或显示 LOD 不能成为删除占用或判定碰撞的依据。

## 2. 现有跨进程服务

HTTP 路由以 `/api/v1` 为前缀。服务端实现见 [SimulationService](../service/SimulationService.cpp)，客户端示例见 [Client](../tools/validate_simulation_service.py)。本机主控还可通过 [SimulationWorkerClient](../gui/SimulationWorkerClient.cpp) 启动本地工作进程。HTTP 会话和原生 Broker 有各自的租约与生命周期。

| 操作 | 接口 | 客户端应做的处理 |
|---|---|---|
| 连接与发现 | `POST /sessions`，`GET /capabilities`、`/scheduler`、`/projects`、`/models` | 保存 `client_id`，后续带 `X-Client-Id`。客户端标识不能代替生产环境用户鉴权 |
| 设计与版本 | `GET /projects/{p}/revisions`，`GET/PUT /projects/{p}/layout?revision=…`，`POST /projects/{p}/layout-plan` | 将布局的 `expected_revision` 和工程发布版本分开。计划用于预览，保存时检查冲突。历史、恢复和发布分别走 `layout-history`、`layout-restore`、`layout-publications` |
| 创建与跟踪 | `POST /runs`，`GET /jobs/{j}`、`/runs/{r}` | 提交 `project_id` 和 `published_revision_id`。收到 202 后等待任务成功，再读取实际状态。对支持幂等的创建和控制请求，重试时复用同一个 `Idempotency-Key`、路径和请求体 |
| 观察与控制 | `POST /runs/{r}/leases`，`POST /leases/{l}/renew`，`DELETE /leases/{l}` | 带 `expected_generation_id`。`run_control` 和同一平台的 `platform_control` 独占，`world`、`equipment_data` 可共享。按返回的 `expires_in_ms` 续租，关闭时只释放自己的租约 |
| 时间与恢复 | `POST /runs/{r}/commands` | 提交 `expected_generation_id`、`control_lease_id` 和 `command`。支持 `play`、`pause`、`step`、`checkpoint`、`stop`、`recover` 和具备相应能力的 `radio_validation` |
| 平台和设备 | `GET /runs/{r}/platforms`、`/equipment`，`POST /runs/{r}/platforms/{p}/commands` | 按平台声明的能力显示控制。当前该 HTTP 控制入口受限于 `set_prescribed_course`，参数为 `heading_deg` 和 `speed_mps`。不能假设它覆盖 Qt 的全部座舱操控 |
| 设备预览 | `GET /runs/{r}/equipment/{e}/preview` | 带 `X-Lease-Id`，可带 `X-Through-Tick` 限制返回时间上界。`product_pending` 表示暂无适用结果。核对 `sim_time_s`，不能把上界当作实际测量时刻 |
| 三维输出 | `POST /views`，`PUT /views/{v}/camera`，`GET /views/{v}/frame`，`DELETE /views/{v}` | 可绑定已发布工程或运行代次。请求可带 `X-After-Frame`。地球可协商 [H.264 单帧或连续输出](engine_sdk.md#远程地球视频)，兼容 JPEG。核对实际编码及 `X-Frame-Token`、`X-Sim-Tick`、`X-Render-Backend`。窗口销毁时关闭视口 |

正式装备数据经 [VoxelEquipmentSource](../include/vsgraysim/broker/VoxelEquipmentSource.h)、[SimDataBroker](../include/vsgraysim/broker/SimDataBroker.h) 和订阅链路交付。显控由 [EquipmentSession](../gui/display/EquipmentSession.cpp) 维护绑定，[PanelProcessing](../gui/display/PanelProcessing.cpp) 处理数据，[EquipmentViewProcesses](../gui/display/EquipmentViewProcesses.cpp) 负责分窗口进程。预览图、设备原始帧和三维窗口截图是三种数据产品，调用方要明确选择。

## 3. 一次完整的凯库拉操作

1. **场景设计。** 用[场景专题](../config/earth/kaikoura-detail.topic.json)定位[编辑工程](../models/Terrain/Regions/kaikoura/semantic/detail.vscene.json)、[分区索引](../models/Terrain/Regions/kaikoura/semantic/editor-sectors.json)和[漫游配置](../models/Terrain/Regions/kaikoura/semantic/roam.json)。区分 5 cm 影像、1 m 裸地 DTM 和当前 5 m 地形单元。加载失败时保留旧工程，列出缺失资源。
2. **编辑到发布。** 记录暂停快照 R，后台导入，返回时用 R 的版本提交。若其他编辑已使版本改变，保留用户计划，重新预览后再提交。成功后用新快照刷新场景树和视口。保存、重开、发布并记录发布号。发布新版本不应暗中改变已启动的运行。
3. **主控单步。** [服务测试](../tests/native_kaikoura_service.py)使用临时目录中的 `kaikoura / initial`。创建运行，等初始化完成后检查 `paused` 和 tick 0，获取 `run_control` 与 `world`。发送下列请求体，替换代次和租约，再等待任务成功并查询 `paused` 和 tick 1。

```json
{
  "expected_generation_id": "<运行返回的 generation_id>",
  "control_lease_id": "<run_control 租约 ID>",
  "command": "step",
  "expected_tick": "0"
}
```

4. **显控与观察。** 按运行获取平台与装备，给需要的设备单独订阅。两个客户端可同时观察一个设备。一个断开时，另一个的订阅仍有效。界面区分设备离线、等待首帧、数据过期和失去控制权。按钮回显先显示待确认，再由运行回报更新。
5. **关闭或故障。** 关闭窗口时停止接收输入，取消待处理请求，收回在途帧并释放视口与订阅。关闭观察窗口不等于停止运行。进程异常时查询任务与检查点。`recover` 要求工作进程已退出、有可用检查点、没有待处理任务。恢复后重新查询代次、获取租约和创建视口，丢弃旧历史。

## 4. 应用侧已有的 SDK

公开头文件在 [engine](../include/vsgraysim/engine/)，业务宿主使用 [CMake 目标](../lib/engine/CMakeLists.txt)。同一语义在进程内通过 C++ 调用，跨进程通过服务请求和带版本的发布传递。

| 入口 | 已实现的操作 | 仍在宿主或专用模块的操作 |
|---|---|---|
| `IProjectService` | 打开专题、检查及发布工程包、应用布局与材质 | 工程目录、普通文件保存、协同修订 |
| `IAssetService` | 准备异步导入、按地理锚点创建模型 | 资产选择、任务进度和确认 |
| `IWorldReader`、`IWorldEditor`、`IWorldSession` | 读快照、射线查询、编辑、撤销、加载、预览推进、只读跟随 | 操作历史栈、图形界面及部分老编辑适配器 |
| `IRunService` | 初始化、运行、暂停、单步、保存恢复点、测量轮询 | 进程重启和代次切换、任务与租约 |
| `IViewService` | 准备场景、窗口提交、离屏读回、剖切帧保留和拾取 | 窗口与设备、相机手势、编码及传输 |
| `IPlatformControl` | 平台状态、航向与航速、表现命令和装备姿态 | 操控权、机型面板、网络命令 |
| `IEquipmentData` | 发现、共享订阅、按地表版本读帧、请求电源切换 | 续租、信号后处理和图表 |
| `IEnvironmentReader`、`IAcousticListener` | 读取天气、水体、云场、声学路径和计量 | 物理状态修改、音频播放 |
| `IDiagnostics`、`IViewService::diagnostics` | 运行与测量耗时、视口版本、瓦片及云场摘要 | 设备级采样、统计窗口和性能界面 |

建议统一携带的标识和失败处理如下。

| 消息 | 必要字段 | 处理策略 |
|---|---|---|
| 操作结果 | 工程版本或运行代次、请求 ID、已确认版本、错误码 | 版本冲突重新获取状态，超时先查任务，避免重复提交。错误信息附具体对象或资源路径 |
| 观察帧 | 运行代次、tick、场景版本、视口和相机序号、帧 ID、云场标识 | 交互窗口可合并过期相机请求，仅保留最近可显示帧。剖切和拾取绑定已显示帧，历史失效则要求重试 |
| 设备帧 | 运行代次、平台与装备 ID、序号、采样起止、格式、单位、有效标志 | 监视预览允许跳帧。原始数据按序交付，队列满时限流或明确报告缺口。记录设备自身采样周期 |
| 性能记录 | 分辨率、GPU、场景版本、帧 ID、GPU 时间、含读回时间、呈现间隔、完整仿真周期、队列等待 | 同场景同相机分开统计稳定段、切换、首次加载、破坏帧的 P50/P95/P99。不能把不同阶段耗时或不同样本的分位数相加 |

**验收顺序建议。** 先用无窗口测试覆盖编辑冲突、暂停重复读、单步与恢复。再用两个观察端检查同一运行代次、tick、云场版本和设备订阅隔离。最后用凯库拉固定相机、UTC、曝光、天气与分辨率检查画面、占用、碰撞和测量。原有脚本只覆盖其中部分路径，后续每拆一个模块都应补齐相应的契约测试。
