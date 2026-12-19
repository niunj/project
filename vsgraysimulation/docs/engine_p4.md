# P4 独立帧图库与多视口提交

2026-12-18 · [模块分层](engine_module_layers.md) · [设备与物理页](engine_p3.md)

## 模块边界

- [RenderGraph](../lib/render_graph/CMakeLists.txt) 只需 C++20 与 Vulkan。编译和安装都不依赖 Qt、地球工程、GPU 设备工厂或服务进程。逻辑通道、图像计划、原生依赖编译和提交参数位于同一库。
- [原生帧图](../include/vsgraysim/render/NativeFrameGraph.h) 按声明顺序为图像的 aspect、mip、层及缓冲区字节区间建立逻辑版本。先由有副作用的通道反向标记所需生产者，再合并显式依赖和读写冲突，按稳定拓扑顺序生成屏障。对相同队列、阶段、访问类型的连续读取可复用已建立的可见性。写入或布局变化会使该记录失效。无生产者读取、同一通道重复声明重叠范围以及循环依赖都应在录制前报错。
- [GPU 后端调用点](../lib/rendering/NativeVoxelRenderer.cpp) 负责真实设备、分配、命令缓冲和围栏。帧图为可选的独立传输批次和图形批次（包含 Compute）生成等待与信号参数，汇总所有消费阶段，未被读取的传输也随帧一起回收。跨队列族页面要求并发共享。当前不支持图形回到传输的反向依赖，也不会自动替独占资源迁移队列族。外部编码缓冲的所有权转移仍由其适配器录制。
- 临时图像按调用方提供的等格式、尺寸、采样数、用途及子资源范围分池。编译器在裁剪后按实际首末使用分配物理槽，前一个逻辑图像的物理访问状态延续到下一次写入。重叠时不能复用，池耗尽会明确报错。未使用的逻辑图像没有物理句柄。当前对 HDR 场景副本复用已有分配，不做任意 VkDeviceMemory 区间重叠绑定。跨队列同时存活的资源和跨帧历史不可加入临时池。
- [云通道](../lib/rendering/NativeCloudTemporal.cpp) 在同一渲染器有序图形队列上共享等尺寸的追踪和引导附件，屏幕光照共用深度金字塔。相机历史、云的时域颜色与元数据、编码器、拾取记录各自独立，帧槽保留独立的动态描述符。切换视口时通过既有跨帧顺序屏障或已完成围栏保证复用安全。

## 双视口

[调度器](../app/web_view/GpuViewHost.inc) 在同一个场景拥有者内比较两个活跃视频请求。上一轮相同的镜头收到单侧更新时，最多延后一轮 2 ms 定时调度，另一客户端到达可立即唤醒。没有等齐时正常提交。普通不同镜头按原调度器选取，允许两帧在途。

[离屏队列](../lib/engine/OffscreenQueue.cpp) 在第二次地形准备前核对同一不可变快照、相机、投影、时间、地球上下文和叠层。宿主限定同专题和相同相机配置，排除轨道、剖切、独立累积的观测轨迹和非外部视频输出。命中时共用地形请求与绘制，一次 [色调映射](../shaders/viewport/native_voxel_display.comp) 写两块各自拥有信号量的 Vulkan 外部缓冲。每路保留帧令牌、编码回执、原生帧序号和拾取元数据。分开后重置跟随视口已过期的渲染历史。调度器的 gpu_owner.shared_scene_output 表示最近一帧是否共享，submissions 为该帧对应的真实提交序号。

## 独立构建与安装验收

在源码根目录运行。没有 Vulkan 设备时，硬件用例可跳过，另两个用例不需要 GPU。

```bash
out=build/p4
cmake -S lib/render_graph -B "$out/graph" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build "$out/graph" -j4
ctest --test-dir "$out/graph" --output-on-failure
cmake --install "$out/graph" --prefix "$PWD/$out/sdk"
cmake -S lib/render_graph/tests/consumer -B "$out/consumer" -DCMAKE_PREFIX_PATH="$PWD/$out/sdk"
cmake --build "$out/consumer" -j4
ctest --test-dir "$out/consumer" --output-on-failure
```

外部 CMake 工程使用 `find_package(VoxelRenderGraph CONFIG REQUIRED)` 和 `target_link_libraries(my_target PRIVATE vsgraysim::render_graph)`。调用顺序是导入资源、声明通道、compile、recordTransfers（有独立上传时）、record、submissions，最后由 GpuBackend 提交。调用方必须保证资源与回调捕获对象至少存活到相应围栏完成。

## 凯库拉双视口实测

正式服务和配套 GPU 工作进程，Release，RTX 4060 Laptop 8 GiB。使用凯库拉 [工程](../models/Terrain/Regions/kaikoura/semantic/detail.vscene.json)，固定 tick 0，相同相机预设、场景时间和曝光。两个 1440×900 Vulkan FD 输出，两个 NVENC H.264 编码进程。每种机位按 P3/P4/P4/P3 和 P4/P3/P3/P4 各跑一次，每次重启服务，前 8 次输入预热，后 30 次计入。每个版本每种机位各有 120 对稳定样本。首次画面包含加载，不清空磁盘缓存。此处测渲染到本机客户端收到完整编码数据，未计解码显示和完整物理仿真。

| 机位与版本 | 首对均值 s | 共享对数 | 单路 GPU P95 A/B ms | 每对 GPU 工作量 P95 ms | 编码 P95 A/B ms | 双路交付 P95 ms | 每秒交付对数 |
|---|---:|---:|---:|---:|---:|---:|---:|
| 同机位 P3 | 10.38 | 0 | 28.16 / 28.97 | 53.61 | 11.93 / 11.97 | 76.93 | 14.53 |
| 同机位 P4 | 8.80 | 120 | 29.94 / 29.94 | 29.94 | 3.26 / 3.23 | 64.01 | 19.02 |
| 不同机位 P3 | 11.16 | 0 | 32.27 / 32.06 | 63.31 | 2.74 / 2.90 | 86.41 | 12.41 |
| 不同机位 P4 | 10.89 | 0 | 31.59 / 30.64 | 61.03 | 2.73 / 2.80 | 84.95 | 12.38 |

同一 GPU 进程内按 X-Native-Frame 序号去重后，把每对请求涉及的 GPU 时间相加，再取 P95。单路 GPU 时间反映其所在整次提交。双路交付为同轮两次请求中较慢一路的历时，包含相机上报、渲染、编码与本机 HTTP 接收。两路的主机显示像素读回均为 0 字节。以下“渲染至收取”对应 X-Render-Readback-Ms，包含 GPU 排队等待，不等同于设备上的着色时间。

| 机位与版本 | 渲染至收取 P95 A/B ms | CPU ms/对 | CPU 占用 % | 进程显存快照均值 MiB | 整卡峰值 MiB | RSS 峰值 MiB |
|---|---:|---:|---:|---:|---:|---:|
| 同机位 P3 | 51.13 / 51.10 | 66.30 | 96.3 | 1511.0 | 2221 | 3191.2 |
| 同机位 P4 | 47.87 / 48.02 | 57.25 | 108.8 | 1329.0 | 2040 | 3141.6 |
| 不同机位 P3 | 60.67 / 60.35 | 64.66 | 80.1 | 1525.0 | 2252 | 3211.4 |
| 不同机位 P4 | 58.66 / 57.69 | 68.32 | 84.5 | 1485.0 | 2184 | 3211.5 |

CPU 总计包括 GPU 主进程和两个编码进程，100% 约为一个逻辑核。每对 CPU 毫秒更适合比较不同吞吐下的成本。整卡峰值每 250 ms 采样，包括其他桌面进程。进程显存是调度器采集的结束时快照。

- 同机位交付 P95 变化 -16.8%，每对 GPU 工作量 P95 变化 -44.1%，CPU 时间/对变化 -13.7%。第 8 次输入的解码图像 RGB 平均绝对差最大为 1.237/255。
- 不同机位交付 P95 变化 -1.7%，每对 GPU 工作量 P95 变化 -3.6%，CPU 时间/对变化 +5.7%。第 8 次输入的解码图像 RGB 平均绝对差最大为 0.461/255。

同机位每对 CPU 工作量下降但吞吐提高，持续请求时 CPU 总占用上升。不同机位不合并相机相关绘制，交付 P95 差值仅 1.46 ms，CPU 成本增加，尚不能认定独立视角稳定提速。分开后再合并、单路编码器退出恢复、停放重用和 GPU 主进程重启均单独验收。所有对照均检查帧令牌、场景 tick、稳态实体页零新增上传、无实体回退和关闭后 CPU、内存、GPU 调度预留回到初值。对照检查为有损编码抽样，不代表每一帧逐像素完全相同。

独立库测试 3 项、安装后外部工程 1 项、正式工程回归 111 项、GPU 专项 9 项分别通过，集合有重叠。硬件传输测试实测图形队列族 0 和独立传输队列族 5。凯库拉 27 个地形块共 432 条查询射线，311 次命中，0 处不一致，最大位置差 0.000040 m。保持 5 m 单元，未变更占用、毁伤和碰撞判定。

## 复测方法

在替换 P3 可执行文件前留存服务及其同版本工作进程，保持 service 和 app 的相对布局。新旧程序使用同一工程数据、同一 Vulkan ICD 和管线缓存设置。在仓库根目录执行，指定已留存的 P3 服务。

```bash
set -e
bin=build/no-vsg-product
service="$PWD/$bin/service/vsgraysim_sim_service"
baseline="$PWD/build/p4/p3/service/vsgraysim_sim_service"
cmake --preset no-vsg-product
cmake --build --preset no-vsg-product -j4
cmake --build --preset no-vsg-contracts -j4
ctest --preset no-vsg-contracts --output-on-failure
"$bin/tests/sim_native_voxel_domain_tests" models/Terrain/Regions/kaikoura/semantic/detail.vscene.json
for mode in matched opposite; do
    opts=()
    if [ "$mode" = matched ]; then opts+=(--matched-cameras); fi
    for order in first reversed; do
        flags=()
        if [ "$order" = reversed ]; then flags+=(--reverse-order); fi
        python3 tests/kaikoura_gpu_sharing.py "build/p4/$order-$mode" --video "${opts[@]}" "${flags[@]}" \
            --service "$service" --baseline-service "$baseline"
    done
    python3 tests/kaikoura_gpu_sharing.py "build/p4/verified-$mode" "${opts[@]}" \
        --merge-pipeline "build/p4/first-$mode" "build/p4/reversed-$mode"
done
VERIFY_NVENC_IPC=1 VERIFY_MATCHED_CAMERAS=1 VERIFY_VIEW_SPLIT=1 \
    python3 tests/kaikoura_multiprocess.py "$service" build/p4/split
VERIFY_NVENC_IPC=1 VERIFY_RENDER_RECOVERY=1 \
    python3 tests/kaikoura_multiprocess.py "$service" build/p4/recovery
```
