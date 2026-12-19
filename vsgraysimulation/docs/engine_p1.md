# P1 · 体素核心库

[引擎分层](engine_module_layers.md) · [P2 更新和碎块预算](engine_p2.md) · [CPU SDK](engine_p0.md) · [四程序构建索引](engine_product_sources.md)

## 模块边界

`vsgraysim::voxel` 是 C++17 静态库。通过 Spatial 使用 Core 和仓内 GLM。可单独配置和安装，不依赖 Qt、Vulkan、CUDA、Bullet、JSON 或地形导入器。四个正式程序都编入了查询、编辑和连通性实现。

| 底层入口 | 负责内容 | 正式调用方 |
|---|---|---|
| [Pages.h](../lib/voxel/include/vsgraysim/voxel/Pages.h) | 稀疏占用、材质分区、写时复制、非零区间、差异枚举 | [地形](../src/earth/VoxelTerrain.h)、[传感器材质](../src/earth/VoxelSensorMaterials.cpp)、[检查点](../src/earth/VoxelVolumeCodec.cpp) |
| [Grid.h](../lib/voxel/include/vsgraysim/voxel/Grid.h) | 局部网格、格地址、邻接、脏列、布尔编辑、沉降 | [高度笔刷](../src/earth/VoxelSculpt.cpp)、[地形更新](../src/earth/VoxelEarthPatch.cpp) |
| [Query.cpp](../lib/voxel/src/Query.cpp) | 双精度 DDA、连续球体与格盒的分段二次求交 | [物理适配](../src/earth/VoxelTerrainPhysics.cpp) |
| [Connectivity.cpp](../lib/voxel/src/Connectivity.cpp) | 六邻接、断键隔离、分块和包围范围 | [结构断裂](../src/earth/VoxelFracture.cpp) |
| [Snapshot.h](../lib/voxel/include/vsgraysim/voxel/Snapshot.h) | 仿真 tick、发布修订、内容修订、准备失败回滚、历史保留 | [世界发布](../src/earth/VoxelScene.cpp) |
| [Changes.h](../lib/voxel/include/vsgraysim/voxel/Changes.h) | 按有序对象 ID 归并比较。调用者定义几何、材质和位姿变化规则 | [场景索引](../lib/voxel_scene_graph/VoxelSceneGraph.cpp) |

## 数据和发布规则

- 单个网格最多 400 万格。局部米制、Y 向上、半开边界，索引为 `(z * ny + y) * nx + x`。来源格式可以有更严格的配额。原有检查点的坐标、游程编码、材料表和断键编号保留。
- 占用每页 4096 位，材质索引每页 256 个 uint16。两者的有效载荷均为 512 字节，另有引用、计数器和目录开销。缺页按零读取，材质零指向默认调色板项。最后一个非零值移除后释放该数据页的引用。
- 复制页表值只复制共享引用。首次有效写入会复制目录和被修改的数据页。占用保留平坦索引，材质采用每组 128 页的二级目录。重复写入相同值保留原页。不同页地址仍需比较内容，支持重新加载和撤销。跨进程以资源 ID、内容版本和格坐标识别，不能传递内存地址。
- 帧内优先通过 `cells()` 读取。旧调用者请求 `occupancy()` 时才生成连续位图。地形表面按非空区间枚举，维持原有三角归属顺序。渲染编译器可以借用已发布页，借用期间必须持有源快照。
- 世界只允许一个写入方。写入者复制当前值、修改、推进版本、完成准备，随后发布只读快照。发布后不得再用可写别名修改该快照。准备回调可读取旧版，不得重入发布，外部副作用应延至成功后执行。消费者若跳过多个版本，可以直接比较自己持有的两版。
- 当前版本每次成功提交加一，内容版本在内容发生变化时单独推进。同 tick 编辑清除旧插值历史。默认环形历史容量 512，保留约两秒与插值所需的边界样本。消费者持有的旧快照可独立存活。
- 精细重建表面保留原有表面求交。物理材料、传感器材料、接触裕量和 Bullet 求解参数仍由原适配层负责。格间距、碰撞精度、显示细分程度分开定义。

## 最小接入

安装后使用 `find_package(VoxelFoundation CONFIG REQUIRED)` 和 `target_link_libraries(my_tool PRIVATE vsgraysim::voxel)`。只需占用查询的调用者可直接使用 Volume。

```cpp
#include <vsgraysim/voxel/Snapshot.h>

void example() {
    using namespace vsgraysim::voxel;
    SnapshotStore<> world;
    Snapshot state(Grid({0,0,0}, 0.25, {32,16,32}));
    world.publish(std::make_shared<const Snapshot>(state));
    const auto previous = world.current();
    Snapshot edited = *previous;
    if (edited.volume.edit(Operation::Union, Shape::Box, {1,1,1}, {0.5,0.5,0.5})) {
        advance(edited, false, true);
        world.publish(std::make_shared<const Snapshot>(std::move(edited)));
    }
    const auto hit = world.current()->volume.raycast({1,3,1}, {0,-1,0}, 4);
    (void)hit;
}
```

## 复现

从工程根目录执行。独立测试包括随机写入的稠密对照、跨页游程、1500 条射线与逐格求交对照、球体扫掠、断键、版本回滚和并发读取。

```sh
cmake -S lib/voxel -B build/p1/voxel -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build/p1/voxel -j4
ctest --test-dir build/p1/voxel --output-on-failure
cmake --build build/p1/voxel --target sim_voxel_page_cost
build/p1/voxel/sim_voxel_page_cost
cmake -DOUT=build/p1/foundation -P lib/foundation/tests/check_standalone.cmake
cmake --preset no-vsg-product
cmake --build --preset no-vsg-product
cmake --build --preset no-vsg-contracts
ctest --preset no-vsg-contracts --output-on-failure
build/no-vsg-product/tests/sim_native_voxel_domain_tests models/Terrain/Regions/kaikoura/semantic/detail.vscene.json
python3 tests/native_kaikoura_service.py build/no-vsg-product/service/vsgraysim_sim_service build/p1/native_kaikoura_service
python3 tests/kaikoura_viewport_video.py build/no-vsg-product/service/vsgraysim_sim_service build/p1/kaikoura_viewport_video
```

## 2026-12-18 本机记录

i7-13650HX，Release，400 万个非零单元。每轮从固定源复制，随机清除一个单元并销毁临时值，预热 20 次，计时 200 次。每列独立计时。该微基准只衡量 CPU 容器。

| P95，微秒 | 连续容器复制和编辑 | 分页复制和编辑 | 分页复制、编辑及差异枚举 |
|---|---:|---:|---:|
| 占用位 | 9.495 | 2.144 | 2.352 |
| 材质索引 | 209.167 | 1.283 | 1.015 |

- 关闭 VSG 的四个程序编译通过，正式回归 103/103。安装后的外部工程测试 6/6。独立库及其依赖的 ASan、UBSan 测试 3/3。
- 凯库拉 27 个地形块共 432 条射线，311 条命中，场景与刚体查询对象及命中状态分歧为零，最大位置差约 0.040 毫米。该差值只说明两条查询路径的一致程度。实测样板的占用格边长仍为 5 米。
- 凯库拉单格温度修改、准备失败回滚、撤销、单步毁伤、碰撞占用和体积检查点重开通过。样板已占满 256 个对象名额，一次需要额外碎块的操作按原预算拒绝，验证了原版保留及事件可取消。在连通块 `coast-r01-c00` 修改 1 格，2 页中替换 1 页。单次雕刻约 0.0011 ms，派生体积重建约 0.051 ms。这两个数字不含完整物理步。
- 编辑态 tick 0、运行态 tick 1 均通过服务视口检查。RTX 4060 Laptop GPU，两个并发 H.264 视口各采集 24 帧，GPU P95 分别为 29.54 和 29.57 ms，客户端发出相机更新到收到编码包的 P95 为 62.65 和 65.64 ms。采样不含客户端解码和屏幕呈现，未做迁移前同机位性能基线。拾取返回建筑及体素索引。
- 仍需处理的开销包括世界对象表复制、受损块派生表面重建、地形高度数组复制、GPU 页的驻留和上传。大场景中动态碎块的独立预算也需要单独设计。P2 应先用版本与变更集驱动 AssetRuntime，验收纯位姿零上传、局部变更只上传受影响资源及 GPU 完成后再释放旧版。
