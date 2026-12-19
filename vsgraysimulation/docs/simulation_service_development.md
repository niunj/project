# 场景设计、仿真主控与显控

`vsgraysim_sim_service` 提供同一套本机 HTTP/JSON 接口给现有 Qt 仿真主控和浏览器。服务按运行会话启动独立世界进程，每个进程拥有自己的 Broker 命名空间、地形与场景快照、检查点和 GPU 测量子进程。Qt 从本机共享的权威场景快照更新原有 Vulkan 视口。浏览器使用 TypeScript、Vite、原生 DOM 和 Canvas 2D。独立的 Vulkan 渲染进程输出三维地球帧，网页在视口上叠加半透明工作面板、相机控件和装备预览。

## 构建与打开

Qt SDK 需包含已有的网络模块和 Qt HTTP Server。浏览器构建工具使用 Node.js 22.12 或更新的 22.x 版本。网页构建产物由仿真服务直接提供。

```bash
cmake -S . -B build
cmake --build build --target vsgraysim_sim_service vsgraysim_launcher vsgraysim_scene_designer vsgraysim_sim_control vsgraysim_control -j 6
npm --prefix web/sim-console ci
npm --prefix web/sim-console run build

export VSGRAYSIM_TAIPEI_DATA_ROOT=/home/mte/EarthData/Taipei80km
export VSGRAYSIM_EARTH_DATA_ROOT=/home/mte/EarthData/World.earth.tms_repo
build/service/vsgraysim_sim_service
```

| 应用 | Qt 可执行程序 | 浏览器入口 | 职责 |
| --- | --- | --- | --- |
| 场景设计 | `build/app/vsgraysim_scene_designer` | [场景设计](http://127.0.0.1:8765/design) | 选取、编辑和保存场景工程，模型工作台和智能部署 |
| 仿真主控 | `build/app/vsgraysim_sim_control` | [仿真主控](http://127.0.0.1:8765/simulation) | 启动、运行、暂停、单步、停止或恢复会话，查看平台和任务状态 |
| 显控 | `build/app/vsgraysim_control` | [显控](http://127.0.0.1:8765/display) | 选择在线会话、平台及装备，接收装备数据 |

浏览器默认地址为 `http://127.0.0.1:8765`。三页各有入口和独立客户端会话，共用半透明面板、地球相机和服务。模型工作台 `/models` 属于场景设计。在仿真主控使用「打开本会话显控」，浏览器会带上当前运行 ID。

Qt 启动器的三个入口分别启动独立进程。可从共享场景启动仿真，再用 Qt 主控的「打开本会话 Qt 显控」，也可在 Qt 显控通过「连接共享会话…」选择运行中的会话。选择后打开该运行会话的 Qt 显控进程，原有在线装备装订、专用装备窗口及飞机座舱/HUD 继续使用本机 Broker。检查点恢复创建新的会话代，原生显控应通过「连接共享会话…」选择恢复后的会话。

```bash
export VSGRAYSIM_SERVICE_URL=http://127.0.0.1:8765
build/app/vsgraysim_launcher
# 或打开指定运行会话
build/app/vsgraysim_sim_control --service-run r1
build/app/vsgraysim_control --service-run=r1
```

三维网页视口使用 `vsgraysim_web_view`，需要启用 GUI 构建选项，并在渲染主机提供 Vulkan 与 Qt offscreen 插件。后台工作进程从离屏帧缓冲读回图像，可以在无 `DISPLAY` 的主机运行。Qt 桌面视口用同一个 Vulkan 渲染核心向交换链呈现。使用 `-DVSGRAYSIM_BUILD_GUI=OFF` 时可单独运行仿真 API。服务的本机项目目录维护在 [projects.json](../config/service/projects.json)，支持登记已有的 `.vtopic.json` 和 `.vsimscene`。管理员可先将新版本放入独立路径，再用新的版本 ID 登记。

## 浏览器工作区

- **场景设计**启动时显示共用的场景目录、场景截图和描述。打开工程后，在同一个地球视口内通过滚轮连续调整距离，通过「全地球」和「定位工程」返回对应观察位置。项目的体素地形、目标和环境在该地球的地理锚点下加载。
- **协作编辑**可从视口下方输入「添加 skywalker-x8 编号 survey-air 到 (20, 250, 50) 米」或「添加 survey-vessel 编号 survey-sea 到 (30, 0, 40) 米」。坐标依次为东、上、南，单位为米。结构化部署方案也接受 `wgs84: [纬度, 经度, 椭球高]`。提交后其他客户端自动更新实时视口和场景树。
- **模型工作台**从场景设计打开。Qt 与 B/S 使用同一模型目录、档案接口和 Vulkan 测量进程。切到「红外 / RCS」后可选择 SWIR、MWIR、LWIR 或 S、C、X、Ku 波段。材质草稿和波段变化会触发预览。模型档案同时保存整模材质和最多 16 个以模型局部米制坐标定义的区域。区域按体素中心取值，重叠字段按列表顺序覆盖。选中场景树中已登记型号的目标后，可以应用档案的指定版本。新导入支持最多 24 MiB、自包含纹理的 GLB。缺少已登记体素定义时，测量使用临时体素化的预览模型。 [模型资源](../models/ASSET_SOURCES.md)
- 红外图使用 GPU P0 波段积分辐亮度。每个波段使用固定色标，图中另列命中像元的辐亮度范围。预览采用标准照明与无路径损耗的观测条件。雷达曲线使用 24 个方位的单站相干直达 IQ，选用 3.0、5.6、9.6 或 15 GHz 的参考频率。曲线以模型尺度和测试距离归一化，反映相对回波强度。
- **仿真控制**由独立网页入口加载，地球下方显示运行、暂停、单步和停止控件。主控显示在线装备状态，装备产品在独立显控中订阅。普通相机操作不推进仿真。
- **显控**选择运行会话和平台后可单独订阅装备。浏览器支持可见光、红外、定位真值和船载测深。雷达、SAR 专用面板和飞机座舱/HUD 使用现有 Qt 显控。两端针对同一装备的租约共同驱动产帧，任一客户端断开后，另一端有效租约继续保有数据需求。
- Qt 与网页通过同一套会话、工程与视口接口进行协作。Qt 默认打开共享场景目录，可用 `--collaborate http://127.0.0.1:8765` 指定本机服务。拖动旋转、Shift 拖动平移、滚轮缩放、双击定位工程，Home 和 End 对应全地球和工程观察位置。两个客户端分别持有相机状态，视口均由 Vulkan 渲染。
- 共享工程沿用 OpenUSD 的基础内容、属性覆盖和组合思路。服务按目标定义、位置、模型材质更新属性版本，串行原子保存。不同目标或属性上的过期预览可合并，同一属性在基版后有过提交则返回 409。图层事务目前保存为服务草稿 JSON。普通 Voxel Topic 已支持写入，已登记的场景包可以只读浏览。Qt 的本机文件工作流可用 `--local` 打开，继续提供本地模型部署、OpenUSD 文件和场景包工具。

## 双场景验收

| 场景 | 台北数据和状态 | 实际发布产品 |
| --- | --- | --- |
| 近海 | GLO-30 椭球高、Sentinel-2B 影像、Skywalker X8 与近岸测量船 | X8 定位真值，测量船单波束测深。海底采用场景内的合成示例地形 |
| 陆地 | 同一组台北新数据，沿用多谱段观测场景 | 原有 Vulkan GPU 的可见光和中波红外 P0 输出，经显示映射后预览 |

飞机和测量船各有独立的操控租约。航向和速度命令在原有固定步之间应用。本轮验证的是预设运动平台的航向和速度指令。装备数据租约可以共享。一个客户端退出后，其他客户端的租约仍可继续驱动场景和设备。

```bash
python3 tools/validate_simulation_service.py
```

验证脚本使用真实场景、世界进程和测量子进程。检查两个运行会话、独立操控、跨会话租约隔离、光学与红外载荷、暂停与固定单步，并注入一次世界进程故障来验证检查点恢复。报告写入 `build/service-validation/api/report.json`。

世界进程按固定步发布真值，GPU 子进程按提交顺序消费每一步的快照和装备需求。同一世界最多保留 4 个尚未发布结果的测量步骤，队列满时等待空位，场景时钟保留所有固定步。暂停、单步确认和检查点会等待已提交的步骤完成。几何版本切换先排空旧版本测量，再准备新版本的 GPU 加速结构。跨版本的积累窗口继续沿用装备原有规则。

状态中的 `measurement_pipeline` 提供队列峰值、最后完成步、因队列满产生的等待、排队时间和提交至发布的延迟。 `measurement_roundtrips` 包含子进程测量和本机 IPC。 `simulation_cycle_p95_ms` 统计世界进程实际执行步进的周期，异步测量和回压未全部计入这一指标。评估实时性时应同时报告连续运行的仿真秒数与墙钟秒数之比。

正式陆地会话的几何发布使用独立修订清单及不可变的占用、外观和高程组件。提交候选和正式发布共用同一份清单，读取端可从最新清单直接打开，也可复用已经解码的组件。恢复仍使用完整的自包含检查点。几何切换会为有效订阅准备装备图，后续新订阅在首次采样时为当前版本编译。原有曝光和积累窗口时序沿用原周期。

`source.topology_timings_ms` 保存最近一次步进中内容版本变化的完整世界步和物理各阶段耗时。`source.gpu_pool.topology_stages` 分别记录归档、解码、传感器几何准备及加速结构构建。浏览器 Vulkan 帧附带实际渲染的 `X-Content-Revision`。单步的 `single_step_complete_ms` 包含世界步进及测量结算，检查点写入由 `checkpoint_ms` 单独报告。

## 当前接口范围

基础路径为 `/api/v1`。运行、时钟命令、平台、装备和租约走统一服务。客户端以 `X-Client-Id` 识别会话，装备预览还需对应的 `X-Lease-Id`。Qt 和网页提交当前已展示的 `X-Through-Tick`，保证装备帧的仿真时间不超过该步。浏览器暂用约 450 ms 的状态轮询，图像使用限宽 512 像素的灰度显示映射。原有装备运行时保留采集分辨率及原始产物。

`GET /runs/{id}/native-preview` 用于同机 Qt 读取快照描述和该运行会话的 IPC 目录，其中的路径只在服务主机有效。Web、浏览器之外的语言客户端可通过同一套 HTTP 接口获取状态。当前限 IPv4 回环地址，用户认证、低延迟三维视频、跨主机任务调度和 OpenUSD 多人编辑仍按[整体接口设计](interfaces/voxel-service-v1.openapi.yaml)分阶段接入。
