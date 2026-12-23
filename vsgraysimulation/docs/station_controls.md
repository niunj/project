# 平台驾驶与装备调参

## 数据归属

`include/vsgraysim/model_packages/stations/` 管理参数校验、驾驶接口和型号分派。各平台的 `platform/<型号>/Dynamics.h` 定义输入字段、边界和动力学。Qt 的 `StationSettings` 和浏览器的 `display-settings.ts` 从同一份 `station.fields` 生成表单。客户端只提交输入，不能写入实际舵角、转速或测距值。

| 操作 | 接口 | 需要的租约 | 回读 |
| --- | --- | --- | --- |
| 驾驶 | `POST /api/v1/runs/{run}/platforms/{id}/commands`，`set_drive` | `platform_control` | 平台快照的 `flight_control.actual` |
| 设备 | `POST /api/v1/runs/{run}/equipment/{id}/commands`，`set_receiver` | `equipment_control` | `station.actual` 为配置回报，采样结果以产品的帧号、时间和参数为准 |

请求携带 `expected_generation_id`、`control_lease_id`、`command_id` 和 `arguments`。服务验证席位和参数，返回异步作业。作业确认代表指令已接收，暂停期间执行机构不会随墙上时间运动。重新下达 `set_prescribed_course` 会退出手动模型。

## 从平台打开单台装备
平台、装备及世界调度器的接口分工见[平台与挂载装备的仿真运行关系](mounted_equipment.md)。

Qt 平台窗口通过“本平台装备”列出当前平台挂载的设备，点击后启动已有的独立显控子进程。B/S 在平台页选中装备后点“打开装备”，浏览器另开窗口。重复打开同一装备会置前已有窗口。驾驶视图保留三维，独立装备窗口不创建三维视口，也不申请世界租约。

- **工作方式**由装备席下达。设备支持的工作方式包括待机、单次和连续。单次完成后保持该次结果，直到下一次触发或切换工作方式。扫描方式、波形、视场和积分时间等只按当前设备声明的字段开放。独立操作员接管时，驾驶员从平台打开的同一装备窗口转为只读。
- **输入**来自仿真。平台位姿、挂载关系、场景、仿真时刻和设备配置由后台提供。回波 I/Q、成像数据送入各自的处理和显示链路。工作方式确认与测量完成是两个不同事件。
- **输出**来自设备实际发布的数据。固定波束测距只显示与回波同帧的判定，候选、无稳定回波与未提供判定分别展示。回波距离不能作为目标身份或位置真值。相机输出图像，测深仪输出水深或无底回波等状态。凯库拉海岸预览采用未标定的相对幅度或灰度。
- **会话限制**由服务端执行。创建会话时提交 `instrument`，包含 `run_id`、`generation_id`、`equipment_id`，可附加 `platform_id` 核对挂载。服务只允许该设备的数据和控制租约、工作方式与参数命令、对应回报及会话清理。重新分配权限后以实时席位为准，实例换代或挂载变更后需重新打开。Qt 本机共享内存入口仍限场景所有者，浏览器协作席使用独立账号。
- **验收**用 `tests/kaikoura_instruments.py` 运行凯库拉单舰用例，依次启动浏览器和启用正式校验钩子的 Qt 显控。测试只装载舰船、雷达与电视，使用主控、驾驶员和光学操作员三个账号。

## 驾驶模型与采样约定

- `DriveModel` 由 `VehicleDrive.h` 按型号注册。新增型号实现 `fields()` 与 `advance()`，明确给出版本、指定航迹限值和控制台类型。未注册型号不提供驾驶接口。
- 模型实例只保存常量。每个世界、每个平台独立保存执行器状态。每次世界步读取一次命令，子步积分后再写回。恢复时检查带版本的动力学状态，旧版无版本状态仍兼容。
- `flight_control.command_tick` 是指令受理步，`sample_tick` 是实际值所属步。仪表从同一条平台消息取 `time.tick` 核对，缺少同一步回报时显示空值。橙色标记为指令，青色条为实际量。条形刻度只用于显示，数值保持原有量程。
- X8 的真空速取末步速度与风速的矢量差。密度以场景锚点高度加局部垂向位置估算，采用近地至 11 km 的标准对流层近似。缺少迎角定义时不输出该字段。升力、阻力和推力为最后一个积分子步所用的力。
- CG-57 按独立参数计算轴系和转向响应，含转弯时的横向漂移。横向正方向为右舷，纵向正方向为舰艏。界面转向率取 `turn_dps` 乘 60，单位为度每分钟。纵横速度属于水平运动分解，未加入海流测量。

## 模型边界

- X8 的 `throttle_pct`、`pitch_deg` 和 `roll_deg` 分别控制电机及两侧升降副翼混控。后两者是舵偏指令，单位为度。风场、升阻力、角动量和重力参与积分。原有升降率限幅仅用于指定航迹控制。
- CG-57 和通用水面舰船使用 `telegraph`、`rudder_deg`，直控转速模式还使用 `rpm_cmd`。推进与方向采用轴系滞后、二次阻力和一阶转向模型。两类平台都使用估算系数，未进行实船或试飞标定。
- 平台运动在世界步内、碰撞之前更新。驾驶模型内部积分步长上限 5 ms，保持世界步长和碰撞配置。只向允许指定运动且没有预设轨迹等冲突的型号开放。
- 脉冲雷达的 `track/{id}` 使用场景真值指向。`echo_range` 在固定波束下对接收 IQ 做距离门跟踪，连续三帧确认。地物也可能产生稳定回波。该模式无法判别目标身份或直接测角。调频和相位编码在 GPU 脉冲响应之后由 CPU 卷积，再叠加接收噪声。
- 光电 `azimuth_deg`、`tilt_deg` 为相对安装方向的角偏置，`focal_mm` 和探测器宽度决定水平视场。`integration_ms` 表示光学曝光或红外积分时间。接收进程切换参数后等待新的完整采样窗口。灰度窗和滤波仅影响显示级产品。

## 回归入口

在已构建原生服务、显控及浏览器客户端，并配置 Vulkan、Qt 和 Playwright 的测试环境中执行。每次使用独立的临时输出目录。

```bash
ctest --test-dir build/no-vsg-product -R '^(station_model_contracts|display_sensor_sessions|display_flight_controls)$' --output-on-failure
service=build/no-vsg-product/service/vsgraysim_sim_service
out=$(mktemp -d)
VSIM_CONSOLES_BROWSER=1 VSIM_CONTROLS_ONLY=1 python3 tests/kaikoura_platform_consoles.py "$service" "$out/drive"
VSIM_TEST_INSTRUMENT_DIR="$out/drive" ctest --test-dir build/no-vsg-product -R '^display_flight_controls$' --output-on-failure
VSIM_CONSOLES_BROWSER=1 python3 tests/kaikoura_operations.py "$service" "$out/browser"
VSIM_CONSOLES_QT=1 python3 tests/kaikoura_operations.py "$service" "$out/qt"
```

海岸用例对照暂停的后台快照检查浏览器五个附加读数，再用同一快照离屏绘制 Qt 仪表，验证转速更新和跨步失效。

中波 P4 使用噪声归一化的局部滤波。Qt 默认沿用 P4 的显示窗，仍可手动开启二次拉伸。光学 P4 对镜头模糊作有限补偿。浏览器取值显示的是反相和十字线之前的 8 位预览值，不能据此读取探测器原始 DN 或绝对温度。固定机位测试在图像上部同一区域取四帧，时间波动按相邻帧差均方根除以 √2 估算。这个指标包含自动灰度窗的影响。

设备用例在凯库拉陆地区块布置两架 X8，检查中心与背景像素差，避免地形遮挡导致纯色图误通过。该检查只验证可辨识性，不等同于辐射定标、空间分辨率或真实装备性能验收。
