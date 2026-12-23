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

### 三条交互输出路径

| 部署 | 输出与同步 | 输入 |
| --- | --- | --- |
| 同进程 Qt | [QtEarthFrameExecutor](../gui/viewport3d/QtEarthFrameExecutor.cpp) 在窗口线程提交原生 Vulkan 交换链。主动截图才请求 CPU 读回 | Qt 本地事件 |
| 同机独立进程 | [SharedViewport](../include/vsgraysim/render/SharedViewport.h) 共享一块 Vulkan RGBA8 显存，接收端在 GPU 上复制到可采样的 sRGB 图像，然后直呈 | 独立控制管道传递鼠标、滚轮、键盘和剖切操作 |
| 远程原生视口 | [WebRTC 工作进程](../lib/media_runtime/rtc/main.go) 通过可靠有序的 DataChannel 传送 NVENC H.264 和帧元数据，[浏览器](../web/sim-console/src/viewport-rtc.ts) 用 WebCodecs 解码 | 默认通过独立的已鉴权 HTTP 相机接口回送绝对姿态和拾取请求。可指定 `?controls=rtc` 在同一通道回送控制 |

地球测试程序默认直呈，指定 `--shared-gpu` 启用双进程。两种模式共用同一份漫游配方。在项目根目录执行以下命令，去掉 `--frames 8` 即可持续漫游。

```sh
bin=build/no-vsg-product/gui/native_earth/vsgraysim_earth
plan=models/Terrain/Regions/kaikoura/semantic/roam.json
"$bin" "$plan" --frames 8
"$bin" --shared-gpu "$plan" --frames 8
```

同机路径要求 Linux 上的同一块 GPU、相同驱动 UUID 和兼容的外部内存与信号量 FD。只在可信父子进程间传递 SOCK_SEQPACKET 端点。首帧传一次专用分配和两枚二进制信号量的 FD，后续帧仅发序号、尺寸和 tick 等元数据。生产端在 GPU 完成后发布，接收端提交所有权获取、复制和释放，完成栅栏后才确认这一代。断链后销毁旧连接，禁止重用未归还的页。接收端采样时只做一次 sRGB 解码和显示编码，已经映射的颜色不再过电影曲线。当前一个连接只支持一个消费者和固定的源尺寸，窗口缩放等比显示，换设备或源尺寸时需重建连接。

### 交互延迟与帧版本

移动时窗口、编码器和拾取仍使用原始画幅。渲染器按已完成帧的 GPU 计时选择 100%、80%、67% 或 50% 的内部宽高。连续两帧超出预留预算才降档，连续 24 帧有足够余量才提高预览档。视口共用的附件只能在提交全部回收后切换。已指定固定超分辨率的离屏任务保留原有配置。

- Qt 窗口与视频输出共用八相位投影抖动及 GPU 时域重建。按运动、深度和对象标识拒绝错误历史。移动时在环境合成后重建，停稳后恢复原始网格并清除预览历史。剖切、诊断图层、画面叠线及精确捕获不采用动态降采样。
- 本地工程的独立视频视口按不可变快照异步准备地形。每个视口最多挂起一个准备任务，同一场景串行更新共享发布缓存。对于姿态小幅变化的地固相机，提交前按最新姿态重算眼点和投影。跳转、换版本和投影变更保留精确准备流程。成对镜像渲染与实时外部快照继续同步准备，避免跨版本合帧。
- 支持 Mailbox 的交换链优先呈现最新帧。可设置 `VSGRAYSIM_PRESENT_MODE=fifo` 强制队列顺序呈现，设置 `VSGRAYSIM_NATIVE_FIXED_RESOLUTION=1` 关闭交互缩放。视频诊断头 `X-Internal-Width`、`X-Internal-Height`、`X-Terrain-Async` 和 `X-Late-Camera` 分别提供内部尺寸、异步准备状态和姿态更新状态。浏览器验收脚本启用 `KAIKOURA_DYNAMIC_CHECK=1` 时检查最后一次输入对应的原分辨率精修帧。

- Qt 在暂停场景漫游时限制未完成的渲染提交。上一帧仍在运行时直接返回事件循环，下一次请求使用最新相机。交换链取图保留独立的超时保护。共享 GPU 窗口通过套接字通知收帧和归还，只有拷贝未完成或窗口暂时不可用时才安排短延时重试。
- 离屏宿主对每个视口最多保留一份已提交画面。同机位的双视口可共享一次绘制。相机移动优先于后台精修，普通压力下相机输入不等固定帧间隔。移动预览将地形子瓦片接纳预算从 96 调到 12，分簇几何误差目标由 1 像素放宽到 1.5 像素。根覆盖与完整兄弟组仍要保留，停稳后按原预算精修。截面查看仍保留完整结构。
- [调度策略](../lib/view_runtime/include/vsgraysim/view_runtime/ViewScheduler.h) 允许一次低成本预览被更新输入替换。持续拖动时保证后续预览能提交。相机版本与仿真 tick 分开，同一机位仍可接收动画。只合并相机状态，仿真控制、编辑指令、拾取回报仍按原协议处理。
- 每个远程地球视口只建一个 NVENC 会话，按需导入两块外部显存。编码采用 P1 低延迟预设，至少 960 × 540 时请求每帧 4 个 H.264 切片，仍逐帧发送独立 IDR。每块独立校验会话与帧序号，收到返回信号确认后才能复用。两个槽都忙时不再追加工作。浏览器只保留最新的完整视频帧，并在解码前及提交画布前核对版本。结束拖动后拒绝落后于最终机位的帧。
- 可用 `X-Video-Slot` 检查缓冲轮换。启用 `VSGRAYSIM_NATIVE_CPU_STAGE_TIMINGS=1` 后，`X-Render-Cpu` 提供准备、录制与等待时间。部分计时相互嵌套，不能直接求和。浏览器测试用输入事件到画布更新衡量交互延迟，连续拖动另记每个已显示版本的输入时间和最后一次移动到最终画面的耗时。该指标不含显示器扫描时间。

### 远程建链和交互

服务构建默认开启 `VSGRAYSIM_BUILD_WEBRTC`，需要 Go 1.24 或更新工具链。依赖由 [go.mod](../lib/media_runtime/rtc/go.mod) 和 go.sum 锁定，离线编译先准备模块缓存。将 `vsgraysim_rtc` 和 `vsgraysim_sim_service` 放在同一目录。只编译本地功能时可用 `-DVSGRAYSIM_BUILD_WEBRTC=OFF`。本机测试可用 localhost，远端浏览器需通过 HTTPS 访问并支持 H.264 WebCodecs。服务侧可用 `VSGRAYSIM_RTC_ICE_SERVERS` 配置 Pion 的 ICE 服务器 JSON 数组。默认直连，跨 NAT 的可达性需要另行验证。

1. 在 `/api/v1` 下建立会话，使用原来的 `X-Client-Id` 和工程权限。创建视口时 `POST /views` 携带 `"video":"webrtc"`、初始相机和工程版本或运行代次。
2. 创建可靠、有序的 `viewport-avc-v1` 数据通道。等待 ICE 收集完成后 `POST /views/{id}/rtc` 发 offer，用同一地址 GET 获取 answer。空闲时每 5 秒检查会话，避免静止画面超过租期。
3. 视频方向使用 [帧协议](../include/vsgraysim/engine/ViewportStream.h)。每帧包含两个大端 32 位长度、UTF-8 JSON 头、Annex B 参数集和 IDR。元数据上限 64 KiB，编码帧上限 4 MiB，单条通道消息最大 16 KiB。发送端按可写额度从最新帧邮箱取数据，客户端解码期间只保留一张最新完整帧。独立帧占用带宽较高，可靠传输在丢包时可能产生队头阻塞。
4. 相机回传只发相机 JSON，不接受对端指定身份或视口。默认的 HTTP 控制与视频分离，避免传输大帧时控制消息一起排队。服务端复用现有相机参数校验和递增的 `input_revision`。剖切需要等到对应相机版本且带 `X-Voxel-Section` 的画面。拾取传回可见画面的 `X-Native-Frame` 及归一化坐标，用 `X-Section-Pick` 的序号核对结果。
5. 退出时关闭对端并 `DELETE /views/{id}`。同一客户端可短期复用已加载的渲染进程，关闭整个会话会清理资源。

地球视口优先将 Vulkan 外部显存交给 NVENC。查看 `X-Video-Path` 和 `X-Host-Readback-Bytes` 区分直接编码和主机中转。模型工作台可从主机图像编码。WebRTC 模式要求 AVC，无法编码时报告错误。原有 `video=h264` 请求和未声明视频格式的老客户端保留 HTTP 兼容行为，浏览器可显式指定 `?transport=avc` 调试 HTTP AVC。上述三条正式路径均不通过 JPEG 交互。

[浏览器实测脚本](../tests/kaikoura_browser_video.py) 检查传输方式、原始像素读回、连续拖动和建筑体素拾取。该脚本要求 Chrome、Playwright 和支持 NVENC 的 NVIDIA GPU。设置 `KAIKOURA_RTC_INPUT=1` 可复测双向通道。设置 `KAIKOURA_BURST_SERIES=1` 可追加十次不同长度的来回拖动，结果写入测试目录的 `series.json`。[本机双路径测试](../tests/kaikoura_native_delivery.py) 使用同一地形，检查 Qt 呈现和子进程回收。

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
