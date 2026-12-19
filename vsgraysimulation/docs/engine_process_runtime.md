# P0.4～P0.7 · 本机多进程执行与调度

[模块分层](engine_module_layers.md) · [基础 SDK](engine_p0.md) · [产品构建索引](engine_product_sources.md)

## 职责与所有权

| 模块 | 入口 | 责任 |
|---|---|---|
| P0.4 进程管理 | [Child](../lib/process_runtime/include/vsgraysim/process/Process.h) 和 [ProcessPool](../lib/process_runtime/include/vsgraysim/process/ProcessPool.h) | 启动、参数及环境、文件描述符传递、退出码、信号与回收。同一会话按角色复用，工作进程由持有句柄的宿主管理 |
| P0.5 共享内存 | [Mailbox](../lib/process_runtime/include/vsgraysim/process/Mailbox.h) | 匿名 memfd、固定容量、进程共享健壮互斥锁、序号与 eventfd 通知。每条通道只允许一个写者 |
| P0.6 资源与负载 | [NodeBudget](../lib/process_runtime/include/vsgraysim/process/NodeBudget.h) 和 [ResourceScheduler](../lib/resource_scheduler/include/vsgraysim/scheduling/ResourceScheduler.h) | 同用户主机账本、并发与加载额度、RAM 和显存准入、进程监测、视口节奏 |
| P0.7 恢复 | [重启状态机](../lib/process_runtime/include/vsgraysim/process/ProcessPool.h) 与 [故障验收](../tests/kaikoura_recovery.py) | 心跳超时、退避、有限重试、旧帧失效。世界写入者必须由拥有业务权限的宿主选择检查点 |

进程内的 DAG、优先级、取消与线程池仍由 TaskRuntime 负责。ProcessRuntime 处理进程隔离。ResourceScheduler 依赖 ProcessRuntime，两个库均采用 Linux C++17，独立编译时无需 Qt、Vulkan、CUDA 和场景数据。基础 SDK 中的旧聚合目标不强制链接进程库。

- 四个产品均链接 ProcessRuntime。桌面应用跳转使用独立会话。启动器持有可关闭的程序句柄。显控子窗、主控工作进程、模型编译和装备测量保留原业务参数和回执校验。
- 服务使用 ResourceScheduler，先领取资源凭据，再启动进程。已经领取凭据的宿主不能再次给 Child 配置同一笔费用。独立 Qt 任务及嵌套工作进程通过 Launch.cost 直接进入同一主机账本。同步模型编译借用等待方的 CPU 时隙，单独登记内存。
- 服务按会话与用途隔离视口控制和编码，按场景发布版本分配 GPU 进程。仅同一所有者、相同场景和发布版本可恢复停放的视口。重开生成新视口 ID 与帧代次，清除旧拾取和历史。关闭视口可保温 15 秒，结束会话立即请求退出，超时再终止。
- [共享 GPU 提交](engine_gpu_sharing.md) 将兼容地球视口的地形、目标页和纹理集中在一个 GPU 进程。相机、拾取和时域历史独立。多机迁移与多显卡选卡仍未实现。进程资源凭据约束并发准入，无法强制限制应用内部的线程数和实际内存分配。

## 消息与故障边界

独立模式下服务托管的视口拥有两对文件描述符。子进程 3、4 写回帧与通知，5、6 接收完整视口配置与通知。配置上限 2 MiB（含标头），帧负载上限 4 MiB，元数据上限 64 KiB。每次按序号读最新完整记录，允许丢弃已被替换的中间机位。首次进入和重启时主动读取最新值，避免丢掉启动前的通知。写者等待互斥锁上限 20 ms。发现锁持有者异常死亡时，读者丢弃未确认的数据。该机制不承诺零拷贝。

共享组另为每个视口传递一对独立的本地序列包套接字端点，供 [Vulkan 与 NVENC](engine_nvenc_interop.md) 交换设备资源描述符及归还确认。外部客户端继续按原协议请求 H.264 或 JPEG。直接命令行运行且未传入 IPC 描述符时，地球渲染程序仍可使用原文件协议。世界命令、测量结果、检查点和工程持久化保留可靠、有序或可重开的既有传输与存储方式。模型编译产物和面板状态仍有文件接口。

渲染工作进程每 2 秒通过事件通道报告存活，180 秒无进展会触发终止。首次和第二次重试分别等待 300、600 ms，恢复持续健康 60 秒后重置计数。超限返回明确错误。重建时只恢复最新完整配置。仿真服务在世界进程异常退出后进入 fault，校验操作租约和检查点才执行 recover，恢复时切换代次并暂停。Qt 本地主控可自动尝试恢复已有检查点。两条路径均不自动重放未确认的操作。

## 调度与监测

| 环境变量 | 用途 |
|---|---|
| VSGRAYSIM_NODE_CPU | CPU 并发额度，上限取进程亲和性允许的逻辑处理器数 |
| VSGRAYSIM_NODE_RAM_MIB | RAM 预留上限，默认物理内存的 7/8 |
| VSGRAYSIM_NODE_GPU_MIB | 显存预留上限，服务在可读取单卡 NVML 时进一步限制到设备总量的 7/8 |
| VSGRAYSIM_WORLD_WORKERS | 同时运行的世界上限，默认 4 |
| VSGRAYSIM_WORLD_LOADS | 同时加载的世界上限，默认 1 |
| VSGRAYSIM_WAITING_RUNS | 额外等待记录额度，默认 8 |

同一主机上的宿主应采用相同的节点配置。每个用户在同一 /dev/shm 下使用一个最多 128 条记录的共享账本。登记与扫描短暂串行，存活状态以打开文件描述锁为准。最后一个凭据销毁或持有进程退出时，内核释放对应锁。守护进程不跨用户读取账本。

服务为世界预留最多 2 个 CPU 时隙、1536 MiB RAM 和 256 MiB 显存。共享模式下每组 GPU 进程预留 1 个 CPU 时隙、2816 MiB RAM、1152 MiB 显存，每个视口增量预留 1 个 CPU 时隙、384 MiB RAM、256 MiB 显存。独立视口仍预留最多 2 个 CPU 时隙、3072 MiB RAM 和 1280 MiB 显存。世界按提交顺序排队，容量不可能满足或等待超过 3 分钟会报告失败。视口超限返回 HTTP 429。

访问 GET /api/v1/scheduler 获取节点预留量、资源压力、等待任务和每个渲染进程的 PID、代次、线程数、CPU 使用率、RSS、GPU 计时指数移动均值、帧间隔和重试状态。采集频率最多每 500 ms 一次。单核满载计 100%。NVML 不可用或适配器无法唯一确定时不猜测显存占用，建议手动配置显存预算。压力上升时按当前任务类别、活跃度、渲染耗时调整帧间隔。停放视口不参与时间分配，保留资源预留。调度不会改变仿真步长、物理精度或传感器采样时序。

## 验收

从项目根目录执行。底层测试包含进程退出、共享内存更新、跨进程预算竞争、强杀后额度回收、退避、内存压力和安装后独立消费。

```sh
cmake -DOUT=build/check-foundation -P lib/foundation/tests/check_standalone.cmake
cmake --preset no-vsg-product
cmake --build --preset no-vsg-product
cmake --build --preset no-vsg-contracts
ctest --preset no-vsg-contracts --output-on-failure
service=build/no-vsg-product/service/vsgraysim_sim_service
VERIFY_RENDER_RECOVERY=1 python3 tests/kaikoura_multiprocess.py "$service" build/check-process/views
python3 tests/kaikoura_recovery.py "$service" build/check-process/world
python3 tests/kaikoura_viewport_video.py "$service" build/check-process/video
python3 tests/native_product_views.py build/no-vsg-product/app config/earth/kaikoura-detail.topic.json build/check-process/qt
```

双视口测试依赖 psutil 与 nvidia-smi，视频测试需要 NVENC 和 FFmpeg。最新对照见[共享 GPU 提交](engine_gpu_sharing.md)。

## 历史数据 · 仅共享主机内存阶段

基准在同一张 RTX 4060 Laptop 上使用凯库拉 1440×900 双视口，相反偏航，预热 8 对机位后采集 30 对。每对两帧都要返回指定输入版本、原生后端和不同图像哈希。P95 取排序后的第 29 个样本。交互时间从发出相机请求到收齐对应帧，包含本机 HTTP 和编解码链路中的编码与传输，不含客户端展示。GPU 与含读回耗时相互包含，不能相加。场景加载、故障恢复和 Qt 窗口测试单列。

| 单次对照 | 原实现 A / B | 双向共享内存 A / B |
|---|---:|---:|
| GPU P95，ms | 58.08 / 57.73 | 61.78 / 62.03 |
| 渲染含读回 P95，ms | 74.53 / 76.98 | 77.72 / 76.48 |
| 机位响应 P95，ms | 179.14 / 179.06 | 107.45 / 104.40 |
| 两个视口均返回首帧，s | 12.38 | 11.53 |

本轮延迟主要改善在机位请求、等待和过期画面处理。GPU 单帧成本没有改善。两进程采样 RSS 峰值约 2775 / 2792 MiB，CPU 均值为单核的 63.5% / 51.1%，两项按进程枚举顺序统计。调度器快照中每个渲染进程用约 1.05 GiB 显存。每 250 ms 采样的整卡峰值 2888 MiB，包括桌面和故障测试。进程结束后资源预留归零。不能据此推断完整仿真耗时或多场景扩展上限。
