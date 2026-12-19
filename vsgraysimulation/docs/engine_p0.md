# P0 · CPU 基础模块使用与验证

[模块分层](engine_module_layers.md) · [上层 SDK](engine_sdk.md) · [P1 体素核心](engine_p1.md) · [P2 资产运行库](engine_p2.md)

Core、Spatial、TaskRuntime 三个模块以 C++17 头文件库提供。CMake 的 INTERFACE 目标仅传递必要的头文件和编译要求。独立测试和外部消费测试会编译并运行实际调用代码。

| 公开目标 | 源码入口 | 直接依赖 | 使用方 |
|---|---|---|---|
| `vsgraysim::core` | [类型](../lib/core/include/vsgraysim/core/Types.h)、[时间](../lib/core/include/vsgraysim/core/Time.h)、[内存](../lib/core/include/vsgraysim/core/Memory.h)、[诊断](../lib/core/include/vsgraysim/core/Diagnostics.h)、[配置](../lib/core/include/vsgraysim/core/Config.h) | C++ 标准库 | 视口帧号、对象标识、场景发布、管线配置 |
| `vsgraysim::spatial` | [坐标](../lib/spatial/include/vsgraysim/spatial/Geodesy.h)、[姿态](../lib/spatial/include/vsgraysim/spatial/Orientation.h)、[导航](../lib/spatial/include/vsgraysim/spatial/Navigation.h)、[相机](../lib/spatial/include/vsgraysim/spatial/Camera.h)、[空间索引](../lib/spatial/include/vsgraysim/spatial/BoundsHierarchy.h) | Core、仓内 GLM | 地形局部变换、轨道几何、实例包围体、相机与物理姿态 |
| `vsgraysim::task_runtime` | [执行器](../lib/task_runtime/include/vsgraysim/task_runtime/TaskExecutor.h)、[任务图](../lib/task_runtime/include/vsgraysim/task_runtime/TaskGraph.h) | Core、Threads | 场景准备、渲染批处理、瓦片解码、Vulkan 管线编译 |
| `vsgraysim::voxel` | [体素核心](engine_p1.md) | Spatial | 体素网格、占用、查询、版本 |
| `vsgraysim::asset_runtime` | [资产运行库](engine_p2.md) | TaskRuntime | 分块缓存、异步加载、版本与预算 |
| `vsgraysim::process_runtime` | [进程与 IPC](engine_process_runtime.md) | Linux、Threads | 工作进程、应用启动和节点资源登记 |
| `vsgraysim::resource_scheduler` | [资源调度](../lib/resource_scheduler/include/vsgraysim/scheduling/ResourceScheduler.h) | ProcessRuntime、动态加载库 | 本地服务的资源准入、负载分配和监控 |

## 上层接入

在仓内按需链接表中目标。旧 `simcore`、`foundation` 头保留源码兼容入口，旧窗口库 `vsgraysim_core` 与基础目标 `vsgraysim::core` 必须区分。迁移后重新编译 C++ 使用方，不假定旧二进制的类型名与新头文件一致。

独立验证命令从仓库根目录运行。它依次建立七个独立工程和兼容工程，安装 CPU SDK，再从另外的 CMake 工程逐个消费其导出目标。全程无需 Qt、Vulkan、CUDA、Bullet、GDAL 或地形资产。

```sh
cmake -DOUT=build/check-foundation -P lib/foundation/tests/check_standalone.cmake
```

模块可单独配置。例如只运行 TaskRuntime 及其依赖 Core 的测试。

```sh
cmake -S lib/task_runtime -B build/tasks -DBUILD_TESTING=ON
cmake --build build/tasks
ctest --test-dir build/tasks --output-on-failure
```

外部项目设置 `CMAKE_PREFIX_PATH` 指向上述安装目录 `build/check-foundation/sdk`。以下示例只给地理工具链接 Spatial。

```cmake
find_package(VoxelFoundation CONFIG REQUIRED)
target_link_libraries(my_geo_tool PRIVATE vsgraysim::spatial)
```

## 热路径和所有权

- 类型化 ID 与计数器在协议边界显式取值。区分场景代次、内容版本、仿真 tick 和呈现序号。旧对象名哈希仍为 32 位，导入方负责检测冲突。日历 UTC 与从原点开始的纳秒时钟分开。日志接收方同步借用字符串，异步写盘前应复制。
- `ScratchArena` 归单个所有者。先销毁使用它的容器，最后 reset。跨线程发布的快照必须拥有自己的数据。[场景发布](../lib/scene_publication/NativeVoxelPublication.cpp) 每个发布器内嵌 64 KiB 临时空间，溢出可向上游申请。需要硬限制时显式指定 `BudgetResource` 或 `null_memory_resource()`。预算只统计经该资源申请的字节，线程共享时上游也必须线程安全。
- 经纬度使用度，ECEF 和局部位置使用双精度米。零航向的局部轴为东、上、南。锚点变化时重建 `LocalFrame`，同一批点复用。包围体树沿用原显示侧浮点布局，按输入顺序返回候选及射线参数，只有方向为单位向量时参数才代表米。体素占用、精确命中、碰撞和传感器继续由原模块判断。
- [场景池](../include/vsgraysim/earth/SceneTasks.h)、[渲染池](../include/vsgraysim/render/VoxelTaskScheduler.h) 和 [地形解码池](../src/earth/NativeEarthTileSource.cpp) 共享实现，按工作类型隔离生命周期和容量。池由宿主持有，禁止逐对象创建。同步 submit 在本池内嵌套或队列饱和时可由调用方执行，通道限制作用于工作线程。交互线程对阻塞 I/O 使用 trySubmit，返回无效 future 时延后请求，禁止在同池占用工作线程等待异步排队任务。
- `TaskGraph::run` 在调用线程协调并等待完成。先登记前驱，后登记依赖节点。就绪节点按优先级从高到低准入，同优先级按注册序，实际完成顺序由运行时决定。预算按单次运行统计已准入任务的预计临时字节与并发数。需要约束实际分配时同时使用 Core 内存资源。取消为协作式，长任务应检查令牌。异常阻止后继启动，等待在途任务结束后再抛出。复用图时调用方维护捕获对象的有效期。
- [实例发布](../lib/scene_publication/NativeVoxelPublication.cpp) 依赖快照键序进行线性合并。改变对象容器或并行发布顺序时必须保持这一约束。[GPU 实例打包](../lib/rendering/NativeSolidInstanceHierarchy.h) 仍归渲染器。物理求解器、GPU 内存与业务时间的所有权均未迁入 CPU 任务层。

## 验收边界

独立工程覆盖内存上限、异常回滚、坐标往返、平行射线、树重拟合、嵌套任务、背压、取消与异常收尾。整机验证使用 `no-vsg-product` 和 `no-vsg-contracts` 预设，以及 [凯库拉后台](../tests/native_kaikoura_service.py) 和 [三个 Qt 视口](../tests/native_product_views.py)。设计器的固定视角 GPU 时间和呈现间隔独立统计，不能代表后台完整仿真周期或连续漫游帧率。

### 坐标转换微基准

```sh
cmake --build build/check-foundation/spatial --target sim_spatial_frame_cost --config Release
build/check-foundation/spatial/sim_spatial_frame_cost
```

以凯库拉附近一个固定锚点转换 65,536 个合成位置，交替运行 23 轮并逐点检查结果相等。分别报告每个点构造变换与批量复用的中位耗时。只测 CPU 变换，不能据此推算整帧加速比例。多配置生成器的可执行文件在 Release 子目录。
