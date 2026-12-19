# 体素引擎 SDK 与桌面、远程视口接入

2026-12-19 · [公共入口](../include/vsgraysim/engine/Engine.h) · [实现](../lib/engine/) · [架构](engine_architecture.md) · [目标分层](engine_module_layers.md) · [完整服务路由](engine_service_interfaces.md) · [程序依赖索引](engine_product_sources.md)

## 外部应用与产品宿主

外部应用使用 [VoxelEngine 发行包](engine_distribution.md) 与 `vsgraysim::sdk`。公共头文件不包含 Vulkan、CUDA、Qt 或场景执行器。标准视口支持独立相机、RGBA8 离屏输出和按帧拾取。自然层支持独立静态链接，见 [自然系统](engine_nature.md)。

以下接口属于现有产品内部宿主。桌面程序和后台服务可直接管理原生表面、设备以及编码器。旧的 `vsgraysim::engine` 聚合入口移到 [NativeEngine.h](../include/vsgraysim/adapters/NativeEngine.h)，内部视口入口移到 [NativeViewService.h](../include/vsgraysim/adapters/NativeViewService.h)。外部程序迁移到新接口时需重新编译。

## 从宿主选择入口

| 使用者 | 接入点 | 宿主仍负责 |
|---|---|---|
| 场景设计器 | `projects()`、`assets()`、`createWorld()`、`commitLandscape()` | 工程选择、预览确认、撤销栈、文件对话框 |
| 主控和后台工作进程 | `createRun()`、`IRunService`、`IPlatformControl`、`IDiagnostics` | 调度线程、进程隔离、控制权、异常恢复策略 |
| 显控 | `equipment()`、`AsyncVoxelSceneReadView`、`createListener()` | 连接与心跳、仪表、设备面板、音频播放 |
| 桌面图形宿主 | `createView()`、`prepare()`、`present()` | 窗口、输入、Vulkan 表面、尺寸和设备生命周期 |
| 离屏图形宿主 | 同一视口的 `prepare()`、`capture()`、`retain()` | 图像编码、帧投递、客户端断开回收 |
| 浏览器和跨语言客户端 | HTTP 会话、运行、视口和装备接口 | 输入合并、图像解码、界面布局、连接恢复 |

### 本机 C++20

完整产品工程内链接 `target_link_libraries(my_app PRIVATE vsgraysim::engine)`。只承载图形视口的目标可以链接 `vsgraysim::view` 并仅包含 `NativeViewService.h`。这两个目标在完整工程配置中提供。它们使用内部 C++ 类型，独立发行请使用上文的 VoxelEngine 包。

```cpp
#include <vsgraysim/adapters/NativeEngine.h>

void inspectScene(const std::string& topic) {
    namespace sdk = vsgraysim::engine;
    auto project = sdk::projects().open(topic);
    auto run = sdk::createRun(std::move(project), sdk::Json::object());
    auto initial = run->snapshot();
    if (!run->tick(false)) throw std::runtime_error(run->diagnostics().dump());
    auto current = run->snapshot();
    auto environment = sdk::environmentReader().sample(*current);
    run->stop();
}
```

正式运行由工作进程持有。此示例假设宿主已完成资源路径、设备和数据服务初始化。工作进程入口见 [SimulationEngineWorker](../service/SimulationEngineWorker.cpp)。`tick(false)` 完成一步后暂停，`tick(true)` 完成一步后保持运行。返回值表示推进是否成功。保存恢复点会等待在途测量并分别统计排空和写盘时间。关闭观察窗口不调用运行的 `stop()`。

### 共用世界与编辑流程

1. 本地编辑会话用 `open({{"scene_json", path}, {"background_loading", true}})` 提交准备。返回 false 表示异步处理中，在所有者线程调用 `poll(true)`，成功时安装暂停世界。加载检查点可传 `checkpoint` 和资源基准文件 `source_path`。加载失败保留上一次提交的场景。
2. 由 `snapshot()` 获取只读状态。异步导入通过 `assets().prepare()` 生成候选，提交时带预期版本。编辑和撤销均由原有体素事务执行。工程发布调用 `projects().publish()`，输入专题需含 `checkpoint`。
3. 观察端调用 `follow()`，随后 `bind(snapshot)`，不能自行推进或编辑。远程解码使用 [SceneReadView](../include/vsgraysim/engine/SceneReadView.h) 的单个后台线程合并待处理发布。切换运行代次时创建新的读取器和观察会话，拒绝旧代次回调。
4. 装备面板持有 `equipment().subscribe(id,type)` 返回的绑定。一个进程内多个 SDK 绑定共享底层订阅，释放最后一个才退订。读取 `latest(expectedSurface)` 遇到版本不符时显示等待，禁止沿用上版结果。设备句柄只在当前进程的有效期内借用。
5. 用 `environmentReader().sample(*snapshot)` 获取相同仿真时刻的气象和介质引用，云场另核对发布摘要。每个听者独立创建声学计量会话。宿主切换探针或代次时传递相应标识。

## 图形与交互协议

本地视口和远程视口共用 [IViewService](../include/vsgraysim/adapters/NativeViewService.h)。每个相机独立维护历史，输入为同一份不可变快照和地固坐标相机，尺寸使用实际像素，垂直视场使用弧度。配置全球目录时保留区域数据源，两者的坐标和覆盖范围不能混用。

- Qt 在窗口线程呈现，正常显示不请求 CPU 读回。按 `presented` 判断是否提交成功，按 `pending` 安排下一次刷新。隐藏和零尺寸窗口暂停提交。参见 [QtEarthFrameExecutor](../gui/viewport3d/QtEarthFrameExecutor.cpp)。
- 离屏端准备好可绘制数据后再读回，编码成功并实际发布后才保留剖切帧。参见 [离屏宿主](../app/web_view/main.cpp)。普通画面不积压拾取历史。
- 输入坐标相对图像内容区，先减去边框和黑边，按相同单位换算为 `[0,1]`。桌面端可用 [ViewPoint::fromPixels](../include/vsgraysim/engine/Interaction.h)。按实际显示的帧号查询，剖切最多保留四帧。过期返回 `expired`，未命中返回 `miss`。命中结果带对象、格坐标和场景版本。显示拾取与物理射线用途分开。

### 可直接复用的远程调用顺序

所有路径以 `/api/v1` 为前缀。可运行的完整客户端见 [凯库拉离屏测试](../tests/native_kaikoura_service.py)。

1. `POST /sessions`，用返回的 `client_id` 填写后续请求头 `X-Client-Id`。用 `GET /projects` 读取真实工程和发布版本。运行模式先获取运行代次与世界租约。
2. `POST /views` 传入 `project_id`、`published_revision_id` 或 `run_id`、`expected_generation_id`，以及初始 `camera`。地球视口可带 `"video":"h264"` 请求硬件编码。保存返回的 `view_id`。当前同一客户端按普通视口与测量视口分槽，多个独立地球窗口应分会话。
3. `PUT /views/{id}/camera` 发送完整相机状态，如 `{"preset":"scene","yaw_deg":7,"pitch_deg":0,"zoom":1,"input_revision":3}`。序号在同一视口严格递增，范围为 0 到 2⁵³−1。连续带序号的请求会忽略重复和乱序值，204 仅表示请求已处理。兼容旧客户端的无序号请求不受此保障，同一视口不要混用。
4. `GET /views/{id}/frame` 带 `X-Wait-For-Frame: 1`，第二次起带上次的 `X-After-Frame`。服务最多等待约 900 ms，204 继续等待，200 根据响应类型解码。连续视频模式再带 `X-Video-Stream: 1`。用 `X-Frame-Token` 去重，`X-Camera-Revision` 确认相机，`X-Sim-Tick` 对齐仿真。暂停时相机可以改变而 tick 保持不动。
5. 在剖切相机请求中附上 `section_pick`，包含 `seq`、`frame_serial`、`x`、`y`。帧号使用实际绘制图像的 `X-Native-Frame`，结果从 `X-Section-Pick` 读取并匹配请求序号。切换视口或重新连接应撤销未完成的拾取。
6. 关闭时中止等待，调用 `DELETE /views/{id}`，释放本客户端的租约，最后关闭会话。发生重启后先核对代次再重新订阅。

### 降低交互延迟的设计约束

每个视口最多保留一个在途相机请求和一个待发送的最新姿态。拖拽期间用显示刷新节奏合并增量，发送绝对姿态，指针抬起立即发送末值。帧请求也只保持一个在途，解码结束后再次核对视口代次和已显示序号，禁止旧图像覆盖新图像。拾取、编辑、控制和保存需要独立的可靠请求与版本确认，不能被拖拽队列丢弃。

### 远程地球视频

[协议常量](../include/vsgraysim/engine/ViewportStream.h) · [NVENC 实现](../lib/engine/NvencAvc.cpp) · [浏览器解析与解码](../web/sim-console/src/viewport-video.ts) · [双视口验证](../tests/kaikoura_viewport_video.py) · [浏览器验证](../tests/kaikoura_browser_video.py)

- 单帧可返回 `video/h264`。连续响应类型为 `application/vnd.voxel.avc-stream`，每条记录依次包含两个大端无符号 32 位长度、UTF-8 JSON 元数据和 AVC Annex B 数据。长度分别对应元数据和码流，最大为 64 KiB 和 4 MiB。元数据取各项 X 响应头，按 HTTP 头规则忽略大小写。客户端按长度拼包，HTTP 分段与帧边界没有必然关系。
- 帧携带参数集和 IDR。单次响应达到 12 帧、累计 1 MiB 或等待约 900 ms 时结束，客户端带最后令牌续接。网络差时独立帧方便丢旧帧，代价是带宽较高。单帧大小可能令最后一条记录跨过累计阈值。
- 编码器按 Vulkan 物理 UUID 选择 CUDA 设备。设备或客户端不支持时可返回 JPEG，前端按实际 `Content-Type` 和 `X-Frame-Codec` 处理。设备能力由运行时决定，`avc_stream` 只声明服务支持该协议。部分模型预览仍是 JPEG。
- 关闭普通地球视口后，同客户端约 15 秒内可重用活着的渲染进程。相同工程、代次和布局可复用已加载世界。新租约重置拾取、相机序列和时域历史。关闭整个会话释放进程。
- 当前编码输入来自 RGBA 主机读回。设备图像直接编码、广域网络实时媒体协议、跨客户端设备页复用和稳定 C ABI 仍为目标。Qt 本机窗口不依赖视频传输。

## 后续地形、草木和水系统

[ILandscapeTool](../include/vsgraysim/engine/World.h) 以只读快照和工具参数生成 `LandscapePlan`。现有地形笔刷已走 `commitLandscape()`，提交前校验暂停状态与基准快照身份，过期时重新生成预览。后续工具继续使用同一事务边界。

| 模块 | 准备数据 | 应验证的约束 |
|---|---|---|
| 地形编辑 | 非破坏性高度层、材料权重、笔刷范围和脏块 | 只更新影响页，边界连续，撤销后碰撞和传感器一致 |
| 草、灌木、树 | 覆盖掩膜、坡度与湿度、稳定种子、分块实例、风场 | 相同输入可重建，避让建筑和铺装，视觉摆动不改变物理占用 |
| 河流、湖泊和海岸 | 水系曲线、水位、流速、河床和岸边距离 | 统一水面高度与采样时间，检查岸线、浮力及测量 |

这些是自研实现的扩展约定。现阶段未引入 UE 运行时或专有源码。显示精度和碰撞精度分开验收。

## 凯库拉验收

以下记录为接入视频链路前的历史基线。当前构建和测试范围见[架构复查](engine_architecture.md)。

2026-12-18 在 RTX 4060 Laptop GPU 上以完整产品 Release 配置运行。VSG 和 OpenUSD 均关闭。四个正式程序通过旧图形符号检查，89 项预设测试全部通过，覆盖 SDK、物理、碎块、地球传感器一致性及原生视口。没有更改体素占用、断裂、碰撞和测量的算法与精度。凯库拉样板采用 5 cm 正射影像、1 m 裸地 DTM 和配置的 5 m 单元。

| 入口 | 实测观察 | 与此前相同入口的历史参考帧相比，8 位 RGB 平均绝对差 |
|---|---|---:|
| 设计器 | 948×721，网格点击切换并恢复，60 样本 GPU P95 18.59 ms，呈现间隔 P95 19.76 ms | 0.0041 |
| 主控 | 910×741，暂停在第 0 步 | 0.0324 |
| 显控 | 1318×160，主控与显控读取同一云场摘要 | 0 |
| 后台服务 | 1440×900，工程第 0 步与运行第 1 步，均通过相机乱序检查 | 两张均为 0 |

三个 Qt 视口各自报告 256 个对象、229 个实体实例、96 个地形瓦片和零实体回退。分别对比各自的历史截图，窗口尺寸和机位不同，未作跨窗口逐像素等价声明。参考位置为本机 `build/retire3/final` 与 `build/retire3/final-service`，本次输出位于 `build/sdk-check`。本机测试结果不能代替所有资产、完整设备链或长期运行验证。

首次未指定已有管线缓存时，工程图像未在 90 秒内返回。复测指定已有缓存，最后一轮工程和运行视口从创建到收到首张 JPEG 分别耗时 28.01 秒和 12.88 秒。相机输入按 1、3、2 顺序提交，画面切到 3 并保持原 tick，后两次请求到收到更新图像的间隔分别为 161 ms、323 ms。此次相机变化帧的 GPU 耗时为 33.84 / 34.05 ms，渲染含读回为 48.48 / 56.04 ms。这些是单次观察，包含场景准备、等待和传输的端到端时间不能作为 GPU 性能。首帧超时原因仍待隔离。

复查时在仓库根目录执行，Qt 图形测试需要可用显示和 Vulkan 驱动。指定已有缓存可通过 `VSGRAYSIM_PIPELINE_CACHE_DIR` 完成。

```sh
cmake --preset no-vsg-product
cmake --build --preset no-vsg-product
cmake --build --preset no-vsg-contracts
ctest --preset no-vsg-contracts --output-on-failure
python3 tools/migration/native_product_map.py --check
python3 tests/native_kaikoura_service.py build/no-vsg-product/service/vsgraysim_sim_service build/sdk-check/service
python3 tests/native_product_views.py build/no-vsg-product/app config/earth/kaikoura-detail.topic.json build/sdk-check/qt
```
