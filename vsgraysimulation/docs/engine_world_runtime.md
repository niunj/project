# 从仿真到画面的运行路径

应用负责场景选择、平台命令、相机和交付策略。引擎中的单一仿真所有者维护世界。增加一台相机无需另开一套物理计算，也无需启动编辑器。

| 边界 | 实现 | 负责 | 不持有 |
|---|---|---|---|
| 资产 | [WorldAssets](../lib/asset_runtime/src/WorldAssets.cpp)、[TerrainImageryStream](../lib/terrain_stream/TerrainImageryStream.cpp) | 解析源身份，按需解码正射影像、材质、边界、植被和水色，复用同源页面 | 仿真时钟、设备 |
| CPU 世界 | [WorldRuntime](../include/vsgraysim/world/WorldRuntime.h)、[仿真源](../src/broker/VoxelEquipmentSource.cpp) | 在仿真步结束时一次发布物理快照、平台遥测、表现状态和装备数据。暂停时可独立替换装备结果 | 相机、GPU 资源、窗口 |
| CPU 画面准备 | [ViewPreparation](../lib/engine/cpu/ViewPreparation.cpp)、[WorldSurfaceBinding](../lib/scene_publication/WorldSurfaceBinding.cpp) | 坐标转换、稳定几何页、地形可见性、相机独立的细节选择、拾取 | GPU 队列、业务写权限 |
| GPU 执行 | [DisplayQueue](../lib/engine/gpu/DisplayQueue.cpp)、[NativeVoxelRenderer](../lib/rendering/NativeVoxelRenderer.cpp) | 设备、帧图、材质与光照、时域历史、提交、完成和读回 | 平台协议、工程文件 |
| 公共 SDK | [Engine.h](../include/vsgraysim/engine/Engine.h) 和 [接入示例](engine_distribution.md) | 绑定、固定版本、提交相机、按交付帧查询和拾取 | 公共 Vulkan 类型、Qt 类型 |

## 版本与数据流

1. 平台命令进入原有 IRunService。TimingBus 仍是时序所有者，Bullet 与体素求解保留原有步长、碰撞和传感器材料。
2. 单写者移动提交业务 JSON 与共享快照，读者只取不可变引用。迟到的装备回报必须匹配原快照身份。多个发布可以处于同一 tick。服务进程的状态包也携带 world_serial。
3. 观察世界绑定一次。固定同一发布后可跨相机检查业务状态。CPU 画面准备共用几何发布、地形准备和地球页面组，每个相机保留自己的可见性历史。CPU 页面复用不代表独立设备之间直接共享显存。
4. 渲染提交时留住所用世界、相机和业务状态。只有 GPU 完成并成功交付 RGBA8 后才更新拾取依据。旧帧不能误选新对象。
5. 主控回放通过本机归档和源清单重新绑定同一组显示资产。没有在传输中嵌入大影像，跨机需要相同资产路径或挂载。离线进程不需要联网取回首帧的场景描述。

## 自然系统与画质

地形使用原实测几何与按需流送的颜色和材质。植被按覆盖图、边界和相机生成近景批次，保留风和透光。水体使用场景海面和本地反射色估计，岸边使用来源清单给出的海床可信范围。影像推定的水色不属于水质测量，草叶也不参与刚体和探测。区域图层的任意河床生成、物种几何库以及完整实时全局光照的画质对标仍需另行验收。

独立测试可在 lib/world_runtime 直接配置 CMake。完整工程中 world_runtime_kaikoura 核对正式归档写读、真实对象姿态及业务版本。render_terrain_imagery_budget 核对不同相机共享解码页及独立降级。发行包示例可在移除工程编译路径后运行。
