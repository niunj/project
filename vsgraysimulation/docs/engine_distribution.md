# VoxelEngine 1.0 发行包

## 构建和接入

在已配置的 Linux 产品工程执行 `cmake --build build/no-vsg-product --target voxel_engine_package`。在构建根目录获得压缩包。也可以运行 `cmake --install build/no-vsg-product --component VoxelEngine --prefix /path/to/sdk`。发行包不包含地形或模型，需要应用指定本地资产目录。该版本要求兼容的 C++20 编译器与 libstdc++ ABI。Vulkan 加载器、操作系统库与显卡驱动由宿主提供。按主工程选项启用的可选导入器需另行核查其运行依赖。

将 SDK 解压后，设置 `SDK` 为包含 lib、include 和 share 的绝对目录。示例可以脱离源码树构建。

```sh
cmake -S "$SDK/share/VoxelEngine/example" -B demo -DCMAKE_PREFIX_PATH="$SDK" -DSDK_TEST_GPU=ON
cmake --build demo
ctest --test-dir demo --output-on-failure
```

```cmake
find_package(VoxelEngine 1 CONFIG REQUIRED COMPONENTS World Graphics)
target_link_libraries(my_app PRIVATE VoxelEngine::World VoxelEngine::Graphics)
```

World、Graphics 和 Simulation 共用一个动态库，避免在同一进程内再创建一份仿真注册表。独立的 Landscape 静态库可以单独链接，不要求创建 GPU 设备。只选择 World 也会加载完整动态库的运行依赖。不要在同一程序里同时链接产品内部静态宿主和此动态 SDK。

## 世界和图形

```cpp
#include <vsgraysim/engine/Engine.h>
#include <stdexcept>

vsgraysim::sdk::Frame capture(const std::string& scene) {
    vsgraysim::sdk::World world;
    world.open(scene);
    vsgraysim::sdk::Camera camera;
    camera.eye={-147.5,85.,64.5};
    camera.target={-228.,49.71348,281.};
    camera.verticalFovDegrees=52;
    vsgraysim::sdk::Viewport viewport;
    viewport.setCamera(camera);
    auto frame=viewport.render(world);
    for(int i=0;frame.pendingTiles&&i<120;++i)frame=viewport.render(world);
    if(frame.pendingTiles||!frame.terrainError.empty())throw std::runtime_error("incomplete terrain");
    return frame;
}
```

世界、仿真和视口各自由单一线程操作。默认坐标为场景局部东、上、南，单位米。earthFixed=true 时位置和向上方向均使用地固坐标。视场单位为度。首次 render 才创建设备，返回 RGBA8 和帧身份。pick 使用归一化坐标及最近交付的帧号，旧帧号返回 Expired。表面页缺少体素归属时 cell 三分量均为 UINT32_MAX。世界射线使用物理查询，屏幕拾取使用上次绘制的位姿及发布表面。海面和纯装饰草叶暂不单独拾取。

World::open 加载原生场景文件。World::save 返回带有 checkpoint 与 landscape 的 voxel-engine-world-v1 文本，使用 World::load 重开，引用外部资源时传入原始场景路径。它与正式专题发布格式各有独立用途。Simulation 使用现有工程和固定步长仿真。bind 绑定一次，观察世界自动读取后续发布。Subscription 负责装备订阅生命周期，latest 可限定表面版本。订阅数据使用主机数组，原生窗口呈现及视频零拷贝由内部宿主执行。

## 业务与实时视口

```cpp
using namespace vsgraysim::sdk;
Simulation simulation(topicPath);
World live;
simulation.bind(live);
if (!simulation.step()) throw std::runtime_error("step failed");
auto sameTick = live.pin();
Viewport left, right;
left.setCamera(cameraA);
right.setCamera(cameraB);
auto a = left.render(sameTick);
auto b = right.render(sameTick);
auto status = left.business(a.serial);
```

业务和仿真可在自己的所有者线程推进。每个观察世界及其 pin 出来的相机组由同一渲染线程串行准备。要让多个渲染线程互不依赖，可预先绑定不同的观察世界。只读观察者不持有仿真线程，生产者退出时保留最后一次发布。pin 仅适用于观察世界。使用 Simulation::setCourse 把平台指令提交给原有平台约束和运动逻辑。

- world.business() 查询当前发布。viewport.business(frame.serial) 只返回最后交付画面对应的状态，旧序号返回空。platforms、presentation 和 equipment 沿用主控的 JSON 格式，按查询请求序列化。
- Version.tick 标记物理步，BusinessFrame.serial 标记业务发布，Frame.serial 标记某个视口的交付。暂停时装备结果可能更新，业务序号仍会增加。
- 交互使用 submit 和 poll。最多两帧在途，满队列、在途换世界或调整分辨率时 submit 返回 false。先取走旧帧再提交最新相机。poll 没有已完成结果时返回空。同步 render 和 configure 要求空队列。
- 绑定仿真时默认采用专题的地球底图、天空和云配置。显式 configure 可覆盖显示设置。实时时间和已启用的场景天气仍来自快照。
- 对 detail.vscene.json，默认读取同目录 roam.json。其他场景可用顶层 world_assets 指向同结构的本地 JSON。它可引用 terrain_imagery_tiers、water_appearance 和 estimated_shore_floor_cutoff_m。影像和水色必须匹配当前坐标框架。缺失或错误时检查 Frame.terrainError。未完成流送时可先显示基础页，再响应 pendingTiles。业务主循环不应阻塞等待高清页。
- 包内示例可用 -DSDK_TEST_TOPIC=/absolute/path/to/project.topic.json 开启仿真测试。加 -DSDK_TEST_GPU=ON 会运行双相机验证。示例中的固定相机使用凯库拉局部坐标。

## 自然层

在暂停的本地世界上取 world.landscape()，构造 nature::Edits 后调用 world.preview，再用 world.commit(candidate, expectedWorldRevision) 提交。提交时同时校验自然层基线身份与物理世界版本。world.undo 允许撤销最近一次自然层提交。旧快照保留原有数据。图层 ID 在同一世界内非零且唯一，优先级较高者胜出，平级选 ID 较大的图层。

地表和植物区域使用左闭右开矩形。河流使用开放折线，沿线插值水位、宽度、深度和有向速度。湖泊和海洋区域使用不重复首点的简单闭合轮廓。水层和禁植区会排除植物，植物密度使用固定世界格和种子生成。水深来自作者输入，河岸距离是近似值。数据不改变物理水位、体素占用和碰撞精度。

Profile 全局参数已经送入视口。局部材质、水域、植物通过 snapshot.tile 和 distribute 提供给后续绘制模块，当前版本不自动在图像中创建河道或树木。运行时自然层修订号只在当前会话中有效，持久化保留图层 ID 和内容。
