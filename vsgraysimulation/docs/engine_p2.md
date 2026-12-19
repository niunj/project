# P2 · AssetRuntime 资产运行库

[模块分层](engine_module_layers.md) · [CPU SDK](engine_p0.md) · [体素核心](engine_p1.md) · [四程序构建索引](engine_product_sources.md)

## 边界和使用

`vsgraysim::asset_runtime` 是 C++17 静态库。只依赖 TaskRuntime 及其基础依赖。CPU SDK 安装后用 `find_package(VoxelFoundation CONFIG REQUIRED)`，按需链接该目标。GDAL、模型解析、CBOR、zlib、Bullet 和 Vulkan 都在它的使用方。

- [Cache](../lib/asset_runtime/include/vsgraysim/asset_runtime/Cache.h) 按种类、规范源、版本、解码表示和块号寻址。一个键只允许一种结果类型。不同解码参数必须使用不同 variant。返回的不可变数据由使用者共享持有。
- `load<T>` 让首个调用者执行解码，供已有加载线程使用。`request<T>` 由有界执行器异步执行，命中返回已完成票据，同键在途工作合并。队列满时返回无效票据。渲染线程可保留旧版并稍后重试，场景加载线程可退回同步加载。不要让工作线程在同一缓存嵌套等待其他在途任务。异步回调按值持有自身依赖。
- 进程内默认 LRU 上限为 96 MiB 和 4096 条，默认 2 个工作线程、64 个排队位置。可见请求与预取的调度权重为 3 比 1。字节数使用解码器申报的驻留负载，不含索引、临时解压空间、外部持有的旧版、显存和其他进程。超大结果可以交付，不进入驻留表。可构造私有 Cache 自定义上限。
- `invalidate` 移除指定种类和源的所有版本，已发出的票据仍可完成。迟到的数据不能覆盖新请求。失败会通知等待者并允许重试。`trim` 只撤销缓存自身的持有关系。
- [File 和 ChunkReader](../lib/asset_runtime/include/vsgraysim/asset_runtime/File.h) 使用文件代际。Linux 计入设备、inode、mtime、ctime 和长度，其他平台使用修改时间和长度。解码后调用 verify。普通文件指纹不提供加密完整性保证。

## 正式路径

| 入口 | 管理粒度和失效规则 |
|---|---|
| [体素绘制归档](../lib/scene_runtime/NativeVoxelScene.cpp) | .vxdraw 默认每块 512 KiB，顺序读取时预取下一块，保留原格式、长度校验和完成校验 |
| [场景包](../src/earth/VoxelScenePackage.cpp) | .vsimscene 共享解压并核对 SHA-256 的 CBOR 字节。quad-v1 只请求相交页，每个地形块最多预取 4 页，单页压缩和展开长度均不超过 8 MiB 时才异步预取。恢复按页号有序执行。保存时已有内容按文件代际复用验证结果、比较规范字节，不重写相同页。仍需序列化并计算摘要 |
| [地形](../src/earth/EarthDataService.cpp) | 对单文件 GeoTIFF 共享 128 像素影像块和双线性插值边界，保留有效掩码。GDAL 句柄局部持有。多文件和外部掩码走原局部缓存。高程采样精度不变 |
| [模型](../src/earth/NativeModelSource.cpp) 和 [纹理](../lib/voxel_assets/AssetStream.cpp) | 非隔离 OBJ 的结构缓存计入 MTL 版本，派生体素键另计漫反射贴图和玻璃掩码。外部纹理按 sRGB 和线性数据区分。嵌入纹理仍跟随模型。隔离导入保持进程边界，其他格式未建立完整的外部依赖图 |
| [显示页](../lib/scene_publication/NativeSolidPublication.cpp) | 位姿变化复用已有页。普通占用变化标记所在砖和邻接面涉及的砖。地形使用变更列范围。保持细分层、额外显示层和图集索引一致，无法保证引用稳定时回退到完整编译 |

[碎块预算](../lib/asset_runtime/include/vsgraysim/asset_runtime/Budget.h) 将原有 256 个编排名额与额外 256 个碎块名额分开。parentId 非空的独立碎块计入后者，包括仍受锚定约束的碎块。场景原有 1600 万格、800 万顶点、128 MiB 地形数据等约束仍然生效。超额时拒绝该事务，不丢弃碎块。固定地形主体保留原网格原点与维度，裁切分离块，保留占用、裂键及碰撞坐标。显示缓存淘汰不会释放仍由仿真持有的体素。旧程序可能不能读取超过 256 个总对象的新检查点。

## 复现

从仓库根目录运行。CPU SDK 独立验证无需图形环境。后半段需要正式程序构建环境、凯库拉本地数据和 Vulkan 设备。

```sh
cmake -S lib/asset_runtime -B build/p2/standalone -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build/p2/standalone -j4
ctest --test-dir build/p2/standalone --output-on-failure
cmake -DOUT=build/p2/foundation -P lib/foundation/tests/check_standalone.cmake

cmake --preset no-vsg-product
cmake --build --preset no-vsg-product -j4
cmake --build --preset no-vsg-contracts -j4
ctest --preset no-vsg-contracts --output-on-failure
scene=models/Terrain/Regions/kaikoura/semantic/detail.vscene.json
bin=build/no-vsg-product
"$bin/tests/sim_native_voxel_domain_tests" "$scene"
"$bin/lib/rendering/sim_native_asset_runtime_tests" "$scene"
python3 tests/native_kaikoura_service.py "$bin/service/vsgraysim_sim_service" build/p2/native_kaikoura_service
python3 tests/kaikoura_viewport_video.py "$bin/service/vsgraysim_sim_service" build/p2/kaikoura_viewport_video
```

## 2026-12-18 凯库拉记录

- **独立验证**　Release 与 ASan/UBSan 各 3/3 通过，含 Core 和 TaskRuntime。安装后 7 个外部消费测试通过。四个正式程序编译通过，无 VSG 合同测试 106/106 通过。
- **物理和查询**　27 个地形块，432 条射线，311 次命中，0 处不一致，最大位置偏差约 0.000040 m。凯库拉原配置每格 5 m。射线误差只描述两条计算路径的一致性。第一个测试点从 256 个对象增加到 258 个，合并主体和碎块后仅移除命中的一格，碎块碰撞占用逐格通过。第二个测试点只分离 2 个占用页中的 1 页。
- **增量发布**　[集成测试](../tests/native_asset_runtime_tests.cpp) 在全场景对 coast-r00-c05 毁伤。逐对象核对冷发布与增量发布的体素页和额外显示单元。新建 2 个非空体素页、复用 12965 个，几何页新建 21、复用 4013，纹理页复用 485。三个独立进程各执行一次，增量发布中位 2.31 ms，从空发布器构建同一份已加载快照中位 2016.57 ms。计时只覆盖 CPU 的 NativeVoxelPublication::update，不含仿真推进、文件加载和 GPU 上传，不能解释为旧版对新版的帧率提升。
- **分块包**　在同一真实地形块另做单块打包。局部读取仅返回 1 页，断裂后 4 页中 1 页摘要变化，重开后完整检查点一致。缓存计费峰值 100663273 字节，低于 96 MiB 上限。合成用例还验证了 257 个对象存档恢复、超预算整体回滚、贴图原路径替换、损坏数据拒绝读取和重新发布。
- **实际视口**　RTX 4060 Laptop，1440×900，凯库拉正式服务通过编辑态与运行态验证。双视口各 24 个 H.264 漫游样本，仿真 tick 固定为 0。冷启动到首帧 8265 ms，恢复已有视口到首帧 94 ms，各为单次观测。下表是服务端计时和本机客户端往返，不能相加，不含客户端解码、显示或完整物理步进。

| 视口 | GPU P95 | 服务报告渲染含读回 P95 | 编码 P95 | 请求到收包 P95 |
|---|---:|---:|---:|---:|
| A | 29.68 ms | 51.77 ms | 2.81 ms | 59.07 ms |
| B | 29.46 ms | 53.11 ms | 2.68 ms | 59.89 ms |

[P3 验收记录](engine_p3.md) 包括版本键到物理页的映射、上传字节与资源回收。当前 CPU 缓存不跨进程。首次加载中的地形准备与发布、双视口交付等待仍应分别测量。
