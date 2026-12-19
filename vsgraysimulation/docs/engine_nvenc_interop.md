# 服务端双视口 Vulkan 与 NVENC 互操作

[GPU 所有权与调度](engine_gpu_sharing.md) · [进程生命周期](engine_process_runtime.md)

## 适用范围

Linux 下同一台机器、同一块支持外部 FD 的 Vulkan 与 CUDA 设备、服务托管的共享地球视口、H.264 输出。每个视口使用独立的设备本地 RGBA8 缓冲和一对二值信号量。CPU 仍负责命令提交、帧元数据、压缩码流和网络。Qt 桌面交换链、独立测量视图、模型工作台、JPEG 和碰撞计算不变。

1. [设备层](../lib/voxel_vulkan/VoxelDeviceContext.cpp) 同时检测外部内存与信号量 FD 扩展。[显示缓冲](../lib/voxel_vulkan/ExternalDisplayBuffer.cpp) 查询导出能力并独立分配，避免把其他视口的分配页暴露给编码器。分配大小和有效像素字节数分别传递。独立分配不计入普通分配器的子分配量，显存对照按 NVML 的进程读数统计。
2. [渲染器](../lib/rendering/NativeVoxelRenderer.cpp) 保持既有曝光、色调映射和叠层，直接将结果写入外部存储缓冲，执行外部队列族释放并发出 ready 信号。该帧跳过主机显示像素映射、回读和 RGBA 邮箱写入。
3. [视口通道](../include/vsgraysim/engine/VideoInterop.h) 使用独立的本地 SOCK_SEQPACKET 和 SCM_RIGHTS。首次绑定传递显存、ready 和 returned 三个 FD。后续只发等待指令与完成元数据。渲染提交成功后即可发出等待指令，无需等待 CPU 收集帧。帧代次变化后重新绑定。
4. [编码器](../lib/engine/NvencAvc.cpp) 按 Vulkan UUID 找到 CUDA 设备。CUDA 导入外部显存并映射为设备指针，NVENC 注册一次，每帧映射和解除映射。专用 CUDA 流等待 ready，独立编码进程用阻塞事件休眠。ready 到达就开始编码，即使渲染进程尚未发送完成元数据。码流只与代次、序号都相同的完成包合并。取得独立可解码的 H.264 访问单元后发出 returned。完成元数据和压缩码流送入原有输出邮箱。
5. [归还协议](../app/web_view/ExternalVideo.inc) 在 returned 完成后才接收与代次和序号匹配的确认，此后 Vulkan 才能在下次提交中等待 returned 并重新取得写权限。编码进程死亡不会让图形队列等待一条尚未发出的信号。确认超时、导出或导入失败时，该视口改用主机路径。NVENC 也不可用时按原协议交付 JPEG。设置 VSGRAYSIM_HOST_VIDEO=1 可以强制走主机路径，恢复直连时取消该环境变量并重启服务。

HTTP 响应的 X-Video-Path 标记 vulkan-fd 或 host，X-Host-Readback-Bytes 仅统计显示像素。直连下 X-Render-Readback-Ms 兼容保留为从渲染提交到帧收集的耗时，此时没有显示像素读回。当前 X-Encode-Ms 从 CUDA 就绪事件返回计到码流就绪，包含映射、编码和解除映射。旧版从收到完成元数据起算，可能包括剩余输入等待。两版均不计归还确认，不能将编码计时差全部归因于硬件变化。端到端从发起相机变更计至本机收到对应帧的完整码流，不含解码、显示和外部网络延迟。各阶段有重叠，不能相加。

## 历史对照 · 主机读回与外部显存

使用同一 NVIDIA RTX 4060 Laptop、同一程序，两个 1440×900 视口共用场景，tick 0，按相反方向偏航。主机、直连、直连、主机各运行一轮。每轮预热 8 对，测量 30 对，每个模式每个视口共 60 帧。P95 采用第 57 个有序样本。两种模式都使用 NVENC H.264，编码设置不变。

| 指标 | 主机读回 | 外部显存 |
|---|---:|---:|
| GPU P95，ms，A / B | 29.534 / 28.769 | 29.332 / 28.607 |
| 渲染提交至收集 P95，ms，A / B | 57.321 / 56.789 | 55.469 / 55.909 |
| 编码 P95，ms，A / B | 3.597 / 3.605 | 3.394 / 3.197 |
| 端到端 P95，ms，A / B | 89.040 / 88.897 | 85.006 / 85.768 |
| 每对取较慢一路，再算 P95，ms | 89.386 | 86.454 |
| 每秒完整交付画面对数 | 11.702 | 12.243 |
| 每对主机显示像素读回，字节 | 10,368,000 | 0 |
| 两个编码进程 CPU 合计，单核 100% | 4.15% | 2.60% |
| GPU 所有者及编码进程 CPU 合计 | 128.4% | 136.3% |
| 每对累计 CPU 时间，ms | 109.71 | 111.32 |
| 进程显存快照，按 PID 去重，MiB | 1525 | 1525 |
| 包括桌面的整卡采样峰值，MiB | 2189 | 2189 |
| 工作进程 RSS 之和峰值，MiB | 3222 | 3174 |

直连减少了原始像素搬运。GPU 主渲染耗时变化很小，整个工作进程组的 CPU 占用仍有上升。按每对图像归一化后 CPU 时间增加约 1.5%。RSS 可能重复计算共享映射。每轮第 8 对代表帧经 FFmpeg 解码，匹配机位的 RGB 平均绝对差为 0.04～0.26 个 8 位色阶，异机位约 23.7。此对照只覆盖本机场景与静态仿真时刻。

## 复测

使用带 NVIDIA Vulkan 驱动的产品构建环境和 FFmpeg、psutil、Pillow。对照脚本逐帧检查视频类型、相机版本、交付路径和主机读回量。故障用例会终止测试服务自己的编码和 GPU 工作进程，回退用例仅向测试子进程隐藏 CUDA 设备。

```sh
s=build/no-vsg-product/service/vsgraysim_sim_service
d=build/check-nvenc
python3 tests/kaikoura_gpu_sharing.py "$d" --video --service "$s"
VERIFY_NVENC_IPC=1 VERIFY_RENDER_RECOVERY=1 python3 tests/kaikoura_multiprocess.py "$s" "$d/fault"
python3 tests/kaikoura_viewport_video.py "$s" "$d/switch"
python3 tests/kaikoura_video_fallback.py "$s" "$d/fallback"
```

## 异步交付与 CPU 工作量对照

保留旧版本的服务程序及其配套的同级 app 目录，在同一 RTX 4060 Laptop 上按旧、新、新、旧运行。两版均使用 Vulkan 外部显存和 NVENC。凯库拉、1440×900、tick 0、每轮预热 8 对再采 30 对，逐帧检查版本、令牌和码流类型。两组分别使用完全相同的双相机轨迹、方向相反的双相机轨迹。每对均等两路收到对应帧后才发下一对。表内 GPU 和编码为各视口 P95，交付为逐对取两路中较晚的一路再算 P95。

| 工况 | GPU A / B，ms | 编码 A / B，ms | 双路交付，ms | CPU，单核为 100% | 进程显存，MiB |
|---|---:|---:|---:|---:|---:|
| 同机位旧版 | 28.47 / 28.81 | 12.47 / 12.40 | 82.01 | 91.2% | 1511 |
| 同机位新版 | 28.49 / 29.00 | 11.87 / 11.92 | 79.46 | 99.2% | 1511 |
| 反向旧版 | 31.40 / 29.79 | 3.20 / 3.32 | 90.45 | 140.4% | 1525 |
| 反向新版 | 30.46 / 31.18 | 2.67 / 2.69 | 85.05 | 85.4% | 1525 |

CPU 按一个共享 GPU 所有者和两个编码进程的工作时间计算。显存按 PID 去重求和，是采样值。四组显示像素主机读回均为零。代表帧 H.264 解码后，新旧同一视口 RGB 平均绝对差小于 0.43 个 8 位色阶。相同机位时 CPU 每对从 64.84 升到 70.15 ms，反向时从 117.19 降到 67.82 ms。独立视口的 CPU 光照缓存能避免切换时反复重建，但相同机位仍会分别更新探针。单个 GPU 的执行成本没有普遍下降。

每个槽独立交付后就可以继续提出新请求。连续交互的测试让两路各发 24 次输入，互不等候。它的单路 P95 不能替代上表的双路屏障 P95。主机其他进程负载会影响结果，尤其是同步等待和首次装载。所有测量都只覆盖本机服务端和本机 HTTP 客户端。

```sh
s=build/no-vsg-product/service/vsgraysim_sim_service
b=build/gpu-pipeline/before/service/vsgraysim_sim_service
python3 tests/kaikoura_gpu_sharing.py build/pair-check --video --service "$s" --baseline-service "$b" --matched-cameras
python3 tests/kaikoura_gpu_sharing.py build/flight-check --video --service "$s" --baseline-service "$b"
VERIFY_VIEW_RESOURCES=1 python3 tests/kaikoura_viewport_video.py "$s" build/continuous-check
```

连续交互实测中，旧版两路 GPU P95 为 32.62 / 32.94 ms，编码 1.80 / 3.11 ms，端到端 90.42 / 95.00 ms。新版分别为 32.36 / 33.06、2.92 / 3.01、69.15 / 67.24 ms。CPU 平均占用从 74.9% 升到 99.4%，每对实际 CPU 时间从 65.39 变为 65.00 ms，进程显存均为 1511 MiB。此项主要改善交付等待，持续满速请求时没有降低 CPU 占用。另一次相同脚本未采进程资源时，旧版交付为 96.43 / 97.30 ms，新版为 65.12 / 65.96 ms。测试还覆盖了拾取、重开、视频格式切换和关闭单个视口。
