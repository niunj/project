# P3 · GpuBackend 设备与物理页

[模块分层](engine_module_layers.md) · [资产运行库](engine_p2.md) · [构建入口](../lib/voxel_vulkan/CMakeLists.txt)

## 接入边界

- [VoxelDeviceContext](../lib/voxel_vulkan/VoxelDeviceContext.cpp) 按 Vulkan 实例、物理设备、图形、呈现和传输队列族复用逻辑设备。混合进程默认开通设备支持的传感器能力。专用离屏进程使用 Display，已有兼容全功能设备时优先复用。不同实例、验证实例、不同呈现约束不能直接共用。图形与传输各自串行提交，整设备等待同时持两把锁。仅有图形队列时走原有有序提交。
- [VoxelGpuAllocator](../lib/voxel_vulkan/VoxelGpuAllocator.cpp) 管理普通缓冲、图像、地址缓冲及映射内存的分配和释放。设备共享预算按渲染器数量分摊，同一渲染器的多个逻辑视口共用驻留集。每帧读取预算，驱动支持 VK_EXT_memory_budget 时每设备最多每 250 ms 查询一次。新增本地分配和外部导出立即扣减，导入单列，避免把别的进程已分配的显存重复计为新物理分配。余量低于 128 MiB 时停止保留冷实体页。预算只约束可重建的显示缓存，不能保证整个进程或驱动绝无超额。
- [PageVersion](../lib/asset_runtime/include/vsgraysim/asset_runtime/PageVersion.h) 支持 AssetRuntime 的资源种类、数据源、代际、变体、分块号。解码后的地形、模型、纹理和实体页沿用双摘要内容寻址，跨文件相同内容可复用。位姿不参与内容摘要。调用方必须在内容或解码语义改变时更新版本，摘要不能用于安全校验。
- [GpuPageTable](../lib/voxel_vulkan/GpuPageTable.h) 为实体页建立候选映射，检查重复版本、重复物理槽和越界。活跃页优先，少量淘汰只排序所需前缀。地形 GPU 自分配分区继续保留。几何、纹理仍有各自的布局和驻留表，共用版本与预算。渲染器组织实际复制和描述符，页池迁移可走独立传输队列，有在途读者的原位写留在有序队列。提交成功后发布，后续访问受队列和信号量约束。[帧上下文](../lib/voxel_vulkan/VoxelFrameContext.cpp) 在最后使用帧的栅栏完成后释放旧资源。
- [GpuPageExchange](../lib/voxel_vulkan/GpuPageExchange.h) 为同机、相同设备及驱动 UUID 的可信 Linux 工作进程提供单写单读通道。一次传 Offer 和三个 SCM_RIGHTS 文件描述符，分别对应独立显存、就绪与归还信号量。生产者用 publish 提交变化的页并传递代次，接收端用 consume 录入 GPU 读命令，等待读者栅栏成功后再确认代次。跨队列族转移所有权。不能伪造确认或复用异常退出进程未归还的通道。一次只允许一代在途，大块高吞吐上传仍使用正式渲染器的暂存区。
- 正式双视口由一个 GPU 主进程持有场景页，两个编码进程通过 Vulkan FD 消费各自的画面。通用共享页接口在独立跨进程测试中验证。没有给每个编码进程再导入一份地形。设备内页号和渲染缓存不改变物理占用、断裂、碰撞、测量或存档。
- [离屏队列](../lib/engine/OffscreenQueue.cpp) 将设备和管线预热与 CPU 场景加载重叠。初次发布动态分配不同大小的任务，按原对象顺序合并。高程采样按 64×64 块缓存双精度原值、掩码和边界行列。光照跨帧复用几何目录，姿态变化重算世界包围盒。

## 独立构建与外部消费

Linux，CMake 3.20+、C++20、Vulkan 1.2 头文件和加载器。使用自定义 SDK 时先设置 VULKAN_SDK。从源码根运行。CPU 用户仍可单独安装 VoxelFoundation，无需 Vulkan。

```bash
out=build/p3
cmake -S lib/voxel_vulkan -B "$out/backend" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build "$out/backend" -j4
ctest --test-dir "$out/backend" --output-on-failure
cmake --install "$out/backend" --prefix "$PWD/$out/sdk"
cmake -S lib/voxel_vulkan/tests/consumer -B "$out/consumer" -DCMAKE_PREFIX_PATH="$PWD/$out/sdk"
cmake --build "$out/consumer" -j4
ctest --test-dir "$out/consumer" --output-on-failure
"$out/backend/sim_gpu_backend_contracts" --ipc models/Terrain/Regions/kaikoura/semantic/imagery/coast-r00-c00-path.png
```

外部工程使用 `find_package(VoxelGpuBackend CONFIG REQUIRED)` 和 `target_link_libraries(app PRIVATE vsgraysim::gpu_backend)`。离线策略测试不创建设备。跨进程测试需要支持外部显存和信号量的 Vulkan 驱动，跳过项不能计为实测通过。

## 2026-12-18 凯库拉实测

RTX 4060 Laptop 8188 MiB、驱动 580.196.07，正式服务、两个 1440×900 视口、H.264 NVENC、固定 tick 0。对照为修改前保留的 P2 服务及配套工作进程。每种机位做两轮 P2/P3/P3/P2，第二轮交换两种机位的测试顺序。每个版本每个机位模式 4 次新进程启动，首对画面取平均，未清空系统文件缓存。每次前 8 对预热，随后 30 对共 120 对合并按最近秩求 P95。双路交付取每次两路请求到收到编码包的较大值。未计客户端解码、屏幕刷新和物理推进。

| 模式 | 首对画面均值 s | GPU P95 A/B ms | 渲染含等待 P95 A/B ms | NVENC P95 A/B ms | 双路交付 P95 ms |
|---|---:|---:|---:|---:|---:|
| 同机位 P2 | 9.778 | 28.65 / 28.95 | 51.53 / 49.76 | 11.94 / 12.01 | 79.80 |
| 同机位 P3 | 9.064 | 29.26 / 29.39 | 52.23 / 49.41 | 11.94 / 11.99 | 77.68 |
| 不同机位 P2 | 9.791 | 32.41 / 31.53 | 60.26 / 60.72 | 2.81 / 2.73 | 89.43 |
| 不同机位 P3 | 8.997 | 32.14 / 30.96 | 59.36 / 59.15 | 2.87 / 3.00 | 88.37 |

服务原有 readback 字段包含提交到完成的等待和帧收取，两个版本的显示像素主机读回均为 0 字节。GPU、编码和交付存在重叠。每路各自保留时域历史，同机位也独立渲染。编码一栏为工作进程的编码调用时间，包含驱动调度等待。各列的 P95 不能相加。

| 模式 | 工作进程 CPU，100% 为一核 | CPU ms/对 | 进程 RSS 峰值和 MiB | 进程显存快照和 MiB | 整卡采样峰值 MiB | 对/秒 |
|---|---:|---:|---:|---:|---:|---:|
| 同机位 P2 → P3 | 93.9 → 94.1% | 64.56 → 64.76 | 3193.5 → 3190.8 | 1511 → 1511 | 2466 → 2480 | 14.56 → 14.56 |
| 不同机位 P2 → P3 | 83.0 → 87.4% | 67.65 → 70.98 | 3221.7 → 3223.0 | 1525 → 1525 | 2478 → 3004 | 12.29 → 12.32 |

整卡每 250 ms 采样，含桌面和其他进程。进程快照不代表进程峰值。去掉纯显示进程不需要的传感器扩展之后，收回中间实现引入的约 41 MiB 额外显存。相对 P2，冷启动缩短约 7～8%，交付改善有限，异视角 CPU 开销增加，整卡峰值也有上升。持续吞吐没有明显改变。采样分析中主要 GPU 通道为不透明表面与天空、稀疏实体查询。双路仍在同一图形队列执行，下一步应分别测量提交前准备、两路 GPU 排队和编码等待。

- 外部 Vulkan 读者核对凯库拉影像的三个原始 16 KiB 数据块。首批上传 32768 字节、只替换第二个物理页上传 16384 字节、原版重发 0 字节。验证层运行未报告错误。预算夹具在首建、扩容、限额、释放四阶段的物理页池字节数为 12288、24576、12288、0，在途峰值 36864。另测了连续入队的编辑和恢复，上一版深度结果保持正确。
- 末次调度快照中每视口复用 14683 个实体页，实体页重传为零。视角移动仍可能上传新进入可见范围的几何。第 8 帧按视口比较解码后 RGB，最大平均绝对差 0.47/255。编码子进程和 GPU 主进程分别异常退出后恢复，视口关闭后 CPU、内存、显存调度预留均归零。
- 27 个地形块上 432 条射线，311 次命中，0 处不一致。实测最大位置差 0.000040 m 是两条查询实现的误差，区域单元仍是 5 m。毁伤后 258 个对象，CPU 发布新建 2 个实体页、复用 12965 个，新建 21 个几何页、复用 4013 个，复用 485 个纹理页。与全量冷发布逐页一致。该次增量发布 2.51 ms，已加载场景冷发布 1909 ms，仅计 CPU 发布。

## 复测

P2 与 P3 服务须分别保留各自的工作进程。下面使用本次本地目录。合并脚本读取原始样本，不平均分位数。

```bash
source build/sdk-check/env.sh
bin=build/no-vsg-product
scene=models/Terrain/Regions/kaikoura/semantic/detail.vscene.json
"$bin/tests/sim_native_voxel_domain_tests" "$scene"
"$bin/lib/rendering/sim_native_asset_runtime_tests" "$scene"
ctest --test-dir "$bin" -R '^(native_sensor_vulkan|render_native_voxel_query_gpu|p3_gpu_.*)$' --output-on-failure
for mode in matched opposite; do
    opts=()
    if [ "$mode" = matched ]; then opts+=(--matched-cameras); fi
    for rep in display repeat; do
        python3 tests/kaikoura_gpu_sharing.py "build/p3/$rep-$mode" --video "${opts[@]}" \
            --service "$PWD/$bin/service/vsgraysim_sim_service" \
            --baseline-service "$PWD/build/p3/p2/service/vsgraysim_sim_service"
    done
    python3 tests/kaikoura_gpu_sharing.py "build/p3/pooled-$mode" "${opts[@]}" \
        --merge-pipeline "build/p3/display-$mode" "build/p3/repeat-$mode"
done
VERIFY_NVENC_IPC=1 VERIFY_RENDER_RECOVERY=1 python3 tests/kaikoura_multiprocess.py "$bin/service/vsgraysim_sim_service" build/p3/recovery
```
