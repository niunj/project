# 体素装备仿真与显控

正式仿真和显控链路让可见光、SWIR/MWIR/LWIR 和雷达设备共用 `VoxelScene` 的实际几何、位姿和版本，通过 `VoxelSensorSession` 执行 Vulkan 成像/回波计算，按装备 ID 发布到原有 `SimDataBroker`。显控复用原有成像、RD、链路和电源面板。正式仿真软件通过 `TimingBus → VoxelEquipmentSource` 接入这一运行时，再通过已有 BrokerNet 发布给原显控。原有传统场景路径仍保留，不会自动改成体素。

正式使用流程：

1. 在现有场景设计器的“场景专题”菜单打开 `config/topics/taipei-equipment.vtopic.json`，必要时用“绑定体素装备配置”选择已有 `.vequipment.json`。
2. 保存专题；“保存并启动仿真”把同一个专题交给现有 `vsgraysim_sim_control`。保存文件也会出现在工作区启动页的已有场景中。
3. 仿真初始化完成后启动原显控 `vsgraysim_control`，在原有在线平台/装备树勾选设备并点击“连接所选”，再播放仿真。
4. 显控接收源端的真实产品和只读场景快照；开关机沿用原有请求和状态回报。显控内不推进另一套体素物理。

```bash
./build/app/vsgraysim_scene_designer --scene-topic config/topics/taipei-equipment.vtopic.json
# 也可分别启动已经保存的工程和原显控：
./build/app/vsgraysim_sim_control /绝对路径/台北场景.vtopic.json
./build/app/vsgraysim_control
```

本地 `--voxel-equipment=/绝对路径/配置.vequipment.json` 保留为明确的开发联调入口，生产默认不打开新选择页。

默认配置是台北新数据的 4×4 km 陆地工作集，外部地球背景仍使用新数据覆盖。载入带原模型表面信息的 F-16 体素目标，提供可见光、MWIR、LWIR、X 波段雷达四个通道。右侧标签切换设备，图像自动适配窗口，双击恢复适配；下方分别显示通道时刻、电源和收帧情况，可关闭某台设备。三维视图中的导航不改变设备孔径；观测位置由装备配置控制。

示例中的固定空中目标、295 K 蒙皮、580 K 尾部局部热源、发射率、介电参数、粗糙度、相对散射强度均为演示假设，未经实机标定。Sentinel-2 RGB 影像用于颜色纹理，并非逐材料 BRDF、温度或 RCS 的实测数据。30 m DSM 不是裸地 DTM，10 m 影像也不提供建筑几何。飞机没有飞行动力学或发动机热传导求解。保留原模型细节不改变物理破坏单元大小。

## 大显控统一入口

直接运行 `./build/app/vsgraysim_control`，进入已有在线平台与装备链接装配界面。链接之后可在工具栏“显控台”或同名菜单切换综合任务、飞机、雷达、红外、光学；沿用已有 F-16、AH-64、A320、MQ-9 机型面板。面板选择不创建源端平台。

综合任务台包含飞机操作台和各传感器面板；雷达、红外、光学模式分别为每台已连接的同类设备生成独立面板。每个面板有设备来源选择，支持 MWIR/LWIR 等同类多设备。切换显控类型保留设备连接，已选机型面板按工作台记忆；隐藏/关闭飞机操纵界面仍会释放飞控接管。

正常工作流程仍为“场景设计 → 仿真控制软件 → 大显控订阅平台遥测与装备数据”。原有跨进程发现、建链、控制回报继续使用。`--voxel-equipment` 是同一大显控的本地体素联调模式，不是新的独立传感器显控程序；体素正式数据源现由仿真控制软件拥有，显控经跨进程链路接收；数值计算目前仍在仿真软件进程内的专用线程，独立后台工作进程属于后续阶段。

本地体素配置可声明 `platforms: [{"id":72,"object":"aircraft","name":"F-16 体素平台","kind":"aircraft","model_heading_deg":180}]`。仪表读取该对象的实际局部位置、地速、姿态与时间；外部三维视图复用同一个场景。物理对象没有提供发动机或飞行控制器时，相应仪表显示缺失，接管按钮禁用；没有用面板选择推定飞行动力学。

## 平台状态与场景音效

场景设计器的“场景专题”菜单、仿真主控的“仿真”菜单，以及大显控地球视图里的“音效”开关，都能为各自的三维视口启用声音。音效默认关闭，便于同时打开多个客户端时选择一个视口收听。构建时检测 Qt Multimedia，运行时通过 `QAudioSink` 输出；没有音频后端也能继续接收和显示状态。可用 `VSGRAYSIM_AUDIO_DEVICE` 指定 Qt 音频设备 ID。

体素专题发布与场景 `tick`、`revision` 对齐的只读 `scene_presentation`。飞机的飞行状态来自当前运动和接地接触。地面平台和船舶根据当前速度报告运动或静止。火箭分离和载荷展开状态来自已有回放的 `presentation_phases`，已有导弹轨迹可展示回放飞行状态。破碎提示来自体素事件日志。传感器分别报告关机、待命、等待首帧、工作或不可用，状态绑定平台 ID、装备 ID 和型号。设计器预览可以显示装备位置和预览状态。

`SceneSoundProfiles.h` 维护平台和装备型号的音色参数。三维相机充当听者，声源随平台和传感器位置移动，后台线程按距离和左右方向混音。连续运行动作使用循环声，接地、破碎和分离事件使用单次音效。暂停、关闭视口和数据失联时静音。当前音源为程序合成，空间音频使用双声道距离衰减与声像定位。

### 空气传播与声级测点

打开 `config/topics/taipei-acoustic-flyover.vtopic.json` 可以看到固定参考声源、加装的示例隔声屏和 Skywalker X8。地球视图的监听点下拉框支持“相机听者”与专题里的命名测点，打开“音效”可以收听选定位置。正式仿真后台按仿真时钟更新固定测点，即使显控没有打开声音也能读取这些测点。

专题的 `acoustics` 对象使用 `version: 1`。`sources` 支持静态声源或随模型运动的挂载。为单个型号配置多条记录即能分开挂载发动机、进排气口或装备风扇。示例中的参考声源和飞越频谱均为假设值。

```json
{
  "version": 1,
  "sources": [{
    "id": "x8-engine",
    "cue": "propeller",
    "mount_object": "flyover",
    "position_m": [0, 0, 0.6],
    "owner": "platforms",
    "owner_id": 880,
    "states": ["flying", "climbing", "descending"],
    "replace_default": true,
    "acoustic_reference_m": 10,
    "spl_bands_db": [76, 82, 85, 89, 86, 83, 77, 70]
  }],
  "probes": [{"id": "无遮拦", "position_m": [-48, 6, 0]}]
}
```

`owner` 可取 `platforms` 或 `equipment`。省略 `mount_object` 时使用场景局部米制坐标，提供时使用对象局部坐标。频带顺序是 63 Hz 至 8 kHz 的八个倍频带，按 `acoustic_reference_m` 处自由场声压级填写。可配置 `forward` 和 `rear_loss_db` 表达简化方向性。参考数据默认标为估算。如果填写 `estimated_source: false`，同时填写 `calibration.source` 和 `calibration.operating_condition`，用于记录来源与工况。

空气求解包括直达声、亚音速移动声源的发声时刻与多普勒、温湿度相关大气吸收、地形与结构遮挡、一次镜像反射。遮挡使用工程近似频带损失，地面反射使用近水平局部表面和频带损失。功率按频带合成并输出 `dB SPL re 20 µPa`、`dBA`、`Pa RMS`、`LAeq`、估算 `LAFmax` 及测量窗口累计 `SEL`。测点级别受声源标定和场景材料精度限制。Qt 播放音量是独立的数字增益。首版工程范围为最多 20 秒传播延时，海水声学、跨介质传播和实机声谱标定留在独立的后续工作。

### 型号包的默认声源挂点

固定翼由 `model_packages/platform/fixed_wing/Acoustics.h` 提供 `engine`、`engine_nozzle` 或 `engine_left` / `engine_right`。F-16C 的喷口坐标与三维尾焰共用。场景可以在平台 `mounts` 中声明同名坐标进行覆盖。工程默认坐标是模型相对位置，安装标定以具体的导入资产和实例覆盖为准。

直升机的 `main_rotor` 和 `tail_rotor` 优先跟随实际旋翼体素对象的桨毂。旋翼转速影响声音的音高和强度，停转的部件停止发声。整体旋翼声的位置在桨毂，随载机移动。光学、红外、雷达和 SAR 的 `fan` 由装备型号包给出相对于已解算装备坐标架的偏移，按装备工作状态发声。若需要覆盖默认声源，可在专题声明对应实例的 `acoustics.sources` 并设置 `replace_default: true`，它会替换该实例的全部默认循环声。

物理接地取地面侧接触点。普通碰撞按碰撞对合并刚接触时刻的多个接触点，优先使用冲量最大的记录。最后一个子步没有保留冲量时，使用接触前沿法线的相对速度判断是否发声。两个运动体之间使用接触两侧坐标的中点。声学路径记录发声位置、传播长度和时延。

运行 `python3 tools/prepare_named_sound_fixture.py build/named-sound-mounts/scene` 可生成台北验收专题。用地球测试程序的 `--scene-ocean-capture` 入口，设置 `VSGRAYSIM_SCENE_TOPIC` 指向生成的 `mounts.vtopic.json`，同时设置 `VSGRAYSIM_NAMED_SOUND_MOUNTS_CHECK=1`。验收使用实际 Vulkan 图像产品驱动相机风扇，比较具名挂点与传播得到的发声点，并核对物理碰撞点和接收声压。

## 台北近海科考与海床测深

在现有场景设计器打开 `config/topics/taipei-underwater-survey.vtopic.json`，保存后交给仿真主控。大显控勾选在线的“船载单波束测深仪”并连接，打开该设备的子显控。子显控显示水深、换能器距海床、仿真往返时间、最近 60 秒水深曲线和电源回报。切换到地球三维视图选择 Alvin 可看潜深、速度及水面、下潜、悬停、水下巡航、上浮状态。

`alvin-hov` 是按 WHOI 公开尺寸绘制的体素外观模型。样例中的下潜航迹由场景时钟播放。海岸使用台北新数据，海床是独立的合成示例地形。`depth_sounders` 配置船体局部安装点、指定的 `seabed_object`、采样周期和量程。后端沿场景垂直方向对该海床的现有表面取样，用固定声速估算往返时间。样例按订阅在世界后台进程中运行，使用 CPU 生成小型测深帧。潜器推进器声和测深提示音均为各型号的合成音效。

针对近距离科考演示，可在单波束设备上启用 `water_column_returns`。更近的体素表面收到回波时，显控用黄点显示水体回波深度，暂停绘制海床读数。回波离开后，青色海床曲线恢复。回波数据含距离和场景时序，沿用现有装备租约及独立声呐显控。原海床测量主题默认沿用海床模式。

运行 `python3 tools/prepare_sonar_crossing.py build/sonar-crossing/scene` 生成 `taipei-sonar-crossing.vtopic.json`。使用 `sim_earth_gui_tests --earth-sonar-crossing <主题文件> <输出目录>` 检查水上、水下和恢复海床三个阶段，设置 `VSGRAYSIM_SONAR_FRAMES=1` 同时导出三维与声呐面板的 25 帧/秒连续帧。

生成时加 `--diesel` 可使用 `models/RealPlatforms/CC0-DieselSubmarine` 中的 65 米级全尺寸模型，生成 `taipei-diesel-submarine.vtopic.json`。该主题使用台北新数据及更深的合成验收海床，沿用已有船载单波束回波、网络帧和显控。

该模型的螺旋桨是独立体素部件，`rotor_drive` 按场景仿真时钟更新轴心姿态、转速和角度。运行 `sim_earth_gui_tests --earth-diesel-propeller <主题文件> <输出目录>` 可录制 50 帧/秒的水下近景，并核对转速回报和旋转后的桨叶射线。

也可直接选择启动界面，例如 `--voxel-equipment=/绝对路径/配置.vequipment.json --workmode=infrared` 或 `--workmode=aircraft`。选择机型面板只改变显示与操纵布局，不会把场景中现有目标自动替换成该机型。

## 专题保存和正式运行边界

既有 `earth-scene-topic-v1` 增加可选 `equipment` 与 `checkpoint` 字段。`equipment` 可引用已有装备配置文件，或内嵌同一配置；内嵌时由外层专题决定所属工程，不保留旧 `topic` 回指。保存使用现有 `voxel-scene-checkpoint-v1`，包含几何、纹理/表面、地形、单元材料、断裂、刚体初态和待执行事件，并保存当前局部机位及 up 方向。编辑器专题预览的天空按该场景时刻显示，关闭重开不会累计墙钟时间。

Save As 先解析源场景、地图与装备引用再保存，防止换目录后相对路径指向错误资源；依赖仍使用本机/部署数据根目录，并非已经实现所有资源的跨机器打包发布。传统编辑器中未接入体素真值的模型拖入、程序化地形/水面编辑会明确拒绝；体素几何与事件编辑继续沿用已有体素场景工坊，本阶段主要完成已有专题的保存、交付和运行。

正式源的场景创建、推进、GPU 装备生成和销毁都在同一专用线程，主时序只提交有界任务，保持原 owner-thread 约束。仿真预览与设备共用本进程已有 Vulkan Device；多个显控三维窗口复用本进程图形设备，避免部署版 VSG 仅支持 deviceID 0 时第二次分配失败。这是进程内设备共享，不是跨进程 GPU 零拷贝。

三维消费者读取源端提交的检查点几何和精确位姿；只做解码/绘制，不独立推进物理。大几何通过同一台机器的临时缓存文件引用，姿态、目录和观测产品继续走已有 UDS。缓存最多保留 8 个几何版本/512 MiB；单版本、专题文件上限 256 MiB。慢消费者丢失旧几何时需按最新描述重同步，不能把旧几何当成新版本。退出或重新初始化回收源端缓存，因此这不是跨机器场景分发协议。

背景地球的数据版本与 `voxel_scene.content_revision` 分开处理：后者用于本链路测量和体素显示一致性，不能传给背景 DEM 的版本校验。显控不叠加默认海面/云量，飞机外部观察使用权威体素目标，不另画一架不响应毁伤的外观代理。

本阶段尚未完成独立 worker 进程、按客户端租约的多显控订阅、全部参数控制，以及体素全场景录制回放；体素模式相关旧录制/回放入口暂禁用，避免产生不完整记录。首次载入与几何资源准备仍有同步阶段；不能据短时联调宣布全部工作负载实时。

## 单元属性

对象级 `material` 向下兼容原来的密度、温度、发射率、反射率和显示颜色，新增：

| 字段 | 含义 |
|---|---|
| `eps_mwir` / `eps_lwir` | 独立波段发射率，0..1；省略时使用 `emissivity` |
| `radar.dielectric_real` / `dielectric_imag` | 复介电参数 |
| `radar.dielectric_model` | 现有后端的固定 / Debye / 金属 / 频率缩放模型，0..3 |
| `radar.sigma0_db` | 现有散射模型的强度参数 |
| `radar.surface_rough` | 雷达粗糙度参数，0..1 |
| `radar.rcs_scale` | 相对回波功率倍数；1 保持强度，0 为零散射 |

`rcs_scale` 通过 `sigma0_db + 10 log10(scale)` 接入现有着色器；零值使用零菲涅尔反射条件。当前回波合成是距离单元内线性分配的短脉冲等效模型；这一入口要求 `pulse_width_s = 1/sample_rate_hz`，使匹配滤波参考为单样本。原后端没有生成长脉冲调频波形，不能直接给脉冲回波施加长 chirp 匹配滤波，否则会产生错误展宽和环绕峰；此类配置会明确拒绝。

材料强度以相对量输入。整机 RCS 的 m² 标定需要实测数据和独立的校准流程。

可在每个对象上配置局部材料：

```json
"sensor_materials": {
  "palette": [
    {"name":"蒙皮假设", "temperature_k":295, "eps_mwir":0.8},
    {"name":"局部热源假设", "temperature_k":580, "eps_mwir":0.95,
     "radar":{"rcs_scale":0.5}}
  ],
  "regions": [
    {"min_m":[-1.2,-2,-7], "max_m":[1.2,1,-4], "material":1}
  ]
}
```

坐标是原对象局部米制坐标；区域按体素中心、左闭右开区间选择，后面的区域覆盖前面的区域。默认使用第 0 项。最多 256 个材料、256 个区域、400 万格。也支持有序不重叠的 `cell_runs: [[起点,数量,材料编号],…]`，线性编号为 `(z*ny+y)*nx+x`；其覆盖优先于区域。材料项继承对象级参数，雷达子字段也逐项继承。

这是传感器属性表，不修改显示贴图，也不修改物理密度。单元异质密度/惯量尚未实现，材料项禁止覆盖 `density_kg_m3` 和 `color_rgba`，防止与刚体或可见纹理产生隐含矛盾。

每个规范三角形保留其原占用单元的编号。目标源表面、体素切口，以及高清/平滑体素地形的三角形均按该编号读取属性；共享边顶点按材料拆分，避免 GPU 平面材料 ID 跨单元串值。未改变几何或破坏精度。

断裂与裁剪碎块保留原属性坐标表；刚体运动只变换位姿；离散沉降会搬移对应单元材料。检查点保存完整属性表及坐标。编辑必须暂停并使用当前 revision，可使用 `kind: "sensor_materials"` 的事务重设该对象属性表，或传 `null` 清除。已有局部表是解析后的独立属性，后续仅修改对象级 `material` 不会隐式重写局部表；需要时显式重新提交局部表。

## 装备配置与数据

`voxel-equipment-v1` 文件声明专题、能见度以及独立的装备列表。支持 `TV`、`SWIR`、`MWIR`、`LWIR`、`RADAR`。同一种波段可有多台设备，ID 必须唯一。每台独立配置分辨率、水平视场、采样周期、光学、探测器和电子学参数。

- `P0`：成像场景物理辐亮度，单位 W/m²/sr。可见光当前沿用总线标量图像格式，取实际 RGB 辐亮度的亮度加权值；没有伪造彩色视频。
- `P4`：成像经过现有光学、探测器与电子学链后的归一化 DN。界面明确标注级别，不能把 DN 当成物理温度。
- 脉冲雷达可用 `P0` 发布 GPU 合成的复数 I/Q，或用 `P2` 发布 GPU 距离–多普勒产品。两者保留 PRF、CPI、载频、距离门和快时间采样率。P0 显控默认显示选定脉冲的完整 I/Q 采样，双线共用一个带零线的纵轴。P2 默认显示 A 扫包络。PPI 使用实际观测方位与斜距，固定波束只积累该方位，径向回波随仿真时间衰减。P2 的 CA/SO/GO 参考窗在线性功率域平均，默认排除峰值以下 100 dB 的 float32 数值尾迹。
- 雷达左侧可切换 PPI 和地物图层，右侧继续显示波形。地物图层在各显控进程后台读取当前场景的地理底图，显示北向、比例尺、帧内雷达站位和真北波束方向。像素提示包含 WGS84 坐标、底图参考椭球高、到雷达的参考斜距。此图层用于地理参照。破坏后的实际回波来自当前体素几何，参考图使用底图的原始高程和影像。雷达接收幅度仍为相对量。
- PPI 的“叠加地物散射”显示源端 GPU 从 CPI 中心脉冲提取的地形散射。它使用同一快照、可见性、波束增益和距离门，在小块传感器像素中保留一个实际散射点，并随帧发布真北方位、斜距和相对功率。点位与回波共用极坐标，地物层显示本帧照射区域。无命中帧清除原地物层。`radar.terrain_layer` 在普通雷达默认开启。台北装备测试区使用指定的陆地参考介电参数，回波幅度为相对仿真值。
- `config/topics/taipei-ground-radar.vtopic.json` 将雷达指向台北地表，可在场景设计和仿真主控中打开。地球测试程序也可使用对应的 `config/equipment/taipei-ground-radar.vequipment.json`。
- P0 默认显示快时间（往返微秒），可切换斜距。脉冲条、PRI、脉宽、首发和采样率由源端的 CPI 元数据推导。`radar.receiver_noise_iq_rms` 是相对复基带噪声 RMS，正式 P0 脉冲雷达默认 `0.015`，`0` 关闭。GPU 在接收归约时将噪声叠加到复数样本，种子按通道和帧变化，可复现。显控的“噪声细看”仅调整显示量程；原始数据也可以在 A 扫、矩阵和距离–多普勒视图中检查。
- `band: "SAR"` 使用与脉冲雷达相同的 `radar` 参数块，发布 `P0` 复数回波。现有 SAR 显控可查看 I/Q 和未聚焦距离–多普勒预览。单个固定孔径样例用于验证采集和传输，聚焦成像需另有逐脉冲孔径轨迹、相位参考与成像模型。
- SAR 面板的“ISAR 聚焦图”模式接收携带 `IsarImageAxes` 的 P3/P4 复数图像，以斜距（横轴）和带符号的横向距离（纵轴）显示散射强度，并保留实际米制比例。显示像素间距和可调的峰值相对 dB 标尺，光标可读取位置、幅度和相对峰值 dB。P0 与普通 SAR 数据可切回相应视图；缺少聚焦数据时，ISAR 模式显示等待状态。`build/gui/sim_display_sessions --radar-capture <输出目录>` 可生成合成回波 PPI、I/Q 曲线及 ISAR 格式演示截图。地球测试程序的 `--equipment-capture` 模式输出接收到地物散射时的同帧开关对照。
- 红外面板显示波段积分辐亮度；没有把已知场景温度伪装成经大气/发射率反演得到的测温结果。旧帧结构的标量发射率/大气透过率缺省值不能用于逐像元反演。

`aperture.position_m/look_at_m/up` 默认使用场景局部坐标；提供 `mount_object` 时使用该对象局部坐标并跟随其刚体位姿。挂载体为空或删除后停止该设备采集；没有推定设备随哪块碎片继续工作。

现有雷达后端使用连续 CPI，设备周期必须等于 `cpi_pulses/prf_hz`（配置不一致会拒绝），FFT 长度为 2 的幂，距离门必须落在物理快时间样本覆盖范围内。关闭或取消订阅的设备跳过 GPU 采集，其他通道继续；重新启用不会补发停用期间的数据。

### 雷达直达传播与地形剖面

在单台设备的 `radar` 下可选用 `propagation`。省略该项时使用原有的相对幅度模型。台北地物雷达配置已启用以下模式。

```json
{
  "propagation": {
    "model": "coherent_surface",
    "one_way_loss_db_per_km": 0,
    "receiver_voltage_gain": 40000
  }
}
```

GPU 按脉冲视角与当前体素场景的规范表面求交，近处不透明表面遮挡后方的直达路径。每个可见命中点用实际入射角计算标量 s 极化菲涅尔系数，按该射线覆盖的投影面积加权。回波再乘上双程电压扩散项 `1/(4πR²)`、双程介质衰减与收发波束权重，以往返时延 `2R/c` 和传播相位 `−4πR/λ` 写入复数 IQ。PPI 地物散射沿用同一扩散和衰减权重。

`one_way_loss_db_per_km` 是设备显式指定的均匀单程功率损耗，`0` 表示只考虑几何扩散。`receiver_voltage_gain` 调整相对 IQ 的接收尺度。该模型适用于不透明表面的单站直达回波，精度受射线采样、几何及材料输入限制。距离上限为 100 km，远距离相位仍受浮点距离精度约束。

`voxel_scene radar-profile SCENE LINK.json` 沿两点之间的垂直剖面采样同一规范地形，输出几何视线状态、主导障碍采样点以及单刀刃近似的单程与互易双程损耗。输入坐标沿用场景的局部米制坐标。 [ITU-R P.526](https://www.itu.int/rec/R-REC-P.526-16-202511-I)

```json
{
  "from_m": [-1400, 1800, 0],
  "to_m": [1400, 1800, 0],
  "lambda_m": 0.03,
  "step_m": 30
}
```

剖面分析要求两端位于地形之上，并报告实际步长和覆盖采样数。数据覆盖不完整，或剖面采样漏掉几何射线检出的障碍时，省略损耗结果。单刀刃损耗用于链路诊断，现有 IQ 合成尚无绕射次级路径、地面多径与大气折射求解。

### 单程电波传播对照

`voxel_scene radio-study SCENE REQUEST.json` 对同一个体素快照输出带模型编号、标准条款、状态码、损耗和功率比的 JSON。浏览器报告可以切换链路、传播模型和剖面图层，导出当前结果。报告生成后可直接离线打开。

```bash
cmake --build build --target voxel_scene
export VSGRAYSIM_TAIPEI_DATA_ROOT=/home/mte/EarthData/Taipei80km
python3 tools/radio_study.py --output build/radio-study/taipei-radio.html
```

请求示例是 `config/earth/taipei-radio-study.json`。坐标采用场景局部米制坐标，同一链路的几何和频率随模型切换保持一致。自由空间报告实施 P.525-5 式 (5)。地形选项使用 P.526-16 §4.1 单刀刃近似，附加损耗来自剖面中最强遮挡样点。真实山地可能需要多障碍模型。云雾选项用 P.840-9 附件 1 §§1–2 的液态水比衰减，沿输入的均匀水平水层求路径积分。台北地形来自实测地形数据，演示水层为设定参数。 [P.525-5](https://www.itu.int/rec/R-REC-P.525-5-202411-I/en) · [P.526-16](https://www.itu.int/rec/R-REC-P.526-16-202511-I/en) · [P.840-9](https://www.itu.int/rec/R-REC-P.840/en)

该工具输出各向同性单程功率损耗。自由空间结果标作基准。地形缺采样、直达路径被挡、频率或角度越界、缺少物理输入时，受影响的模型返回状态码和空值。斜距与几何时延仅描述直达参考线。气体、雨与云的计算可分别查看，也可沿通视路径合计。后台批量接口、C++ 接入和算例见[电波传播模型库](radio_propagation_library.md)。

几何、材质、纹理和传感器资源在发布前共同准备；失败则回滚场景。曝光/CPI 跨破坏版本会丢弃并计数，绝不拼接新旧几何。显控按场景版本拒收旧数据。新数据源启动时清空同 ID 的旧缓存。

打开 `config/topics/taipei-receiver-suite.vtopic.json` 可并排检查两台不同视场和光学配置的可见光相机、两台不同波段红外、两台不同采样率和脉冲数的脉冲雷达，以及一路 SAR 回波。成像设备输出 P4，雷达和 SAR 输出 P0 并跳过源端距离–多普勒生成。多装备仍沿用租约启动 GPU 工作进程，操控台与各装备的显示进程沿用原有链接流程。

可使用 `python3 tools/validate_multi_display.py --receiver-only --topic config/topics/taipei-receiver-suite.vtopic.json --output build/sensor-receiver/formal` 保存并重开专题，再在原仿真控制器与七个独立显控窗口之间核对帧号、场景版本和载荷摘要。这个验收范围是装备收发与显示，综合装订窗口的三维压力由该验证器的完整模式覆盖。

这一首轮配置明确采用晴空陆地观测，星历、UTC 和能见度供显示与测量共同使用。尚未接通云场历史到这一装备启动入口；当前 GPU 光谱传感器也不支持海水折射、水下辐射传播，含海洋的场景会显式拒绝。没有移除原海洋场景或用屏幕着色替代海洋测量。

## 原生验收

```bash
./build/gui/sim_earth_gui_tests --equipment-capture \
  /home/mte/FOLD/GitProject/vsgraysimulation/config/equipment/taipei-multispectral.vequipment.json \
  /home/mte/FOLD/GitProject/vsgraysimulation/build/voxel-equipment/accepted

ctest --test-dir build -R 'voxel_equipment_channels|voxel_earth_sensor_consistency|display_sensor_sessions' --output-on-failure
```

验收输出包括实际 Vulkan 地球截图、每台设备面板、实际 float32/complex64 数据与元数据，以及 `report.json`。工作台截图由 Qt 面板截图与其原位置的 Vulkan 帧读回组成，因为 Qt backing store 无法读取原生 Vulkan 子窗口。

性能分别记录稳定冻结场景的 Vulkan 提交并等待完成、中位/P95，动态 tick 中的场景推进、装备生成和完整 tick 墙钟耗时。完整 tick 包括按各自周期采集的设备，不等于每个 tick 同时采集所有设备。截图编码、数据导出、初始加载与 UI 事件处理未计入 tick，不能据此宣称完整应用实时。

## 三个正式软件的实际联调

在可用的 X11/Vulkan 桌面与台北新数据环境中，使用 `BUILD_TESTING=ON` 构建后运行：

```bash
python3 tools/validate_formal_chain.py --output build/formal-chain/accepted
ctest --test-dir build -R 'voxel_formal_project_link|voxel_equipment_channels|simulation_product_process_link|display_sensor_sessions|display_workspace_profiles|display_earth_context|designer_flight_configuration' --output-on-failure
```

验证器启动原场景设计软件保存专题，退出后用第二个真实进程重开，再启动正式仿真和原显控。测试驱动点击原在线树、链接按钮及电源按钮；检查未链接时不出数、四台设备接收真实产品、单通道关闭不影响其他设备、重新开机恢复和暂停保留数据。暂停后校验源端与显控每个最新产品的帧号及原始载荷 SHA-256。截图来自各软件实际 Vulkan 读回与其所在 Qt 窗口，不替换传感器画面。

测试自动化仅在 `BUILD_TESTING` 构建且显式设置 `VSGRAYSIM_FORMAL_CHAIN_DIR` 时启用，不改变正常启动流程。验收条件、截图、JSON 与日志见 `build/formal-chain/accepted`；这些是晴空陆地四设备链路验收，不是全天候、海洋光谱或长期性能验收。

## 装备型号与三维视场

装备实例由原有的 `id`、`platform_id` 和在线装备注册定位。雷达、可见光和红外装备按型号提供默认三维样式，也可通过 `visual.model_id` 选择。型号名称与实例编号独立，同型号的多套装备可以使用各自的挂点和显示参数。

- `include/vsgraysim/model_sdk/EquipmentVisual.h` 定义纯 C++ 的三维显示接口。型号返回配色、尺寸以及主瓣或视锥的形状。公共视口负责 VSG 几何、缓存和世界坐标变换。
- `include/vsgraysim/model_packages/equipment/` 按装备族存放型号实现。同族可以复用实现，使用独立型号 ID。当前注册 `maritime-radar-1`、`maritime-radar-2`、`optical-camera-1`、`optical-camera-2`。新增型号时实现接口并在 `VisualRegistry.h` 登记。型号后续可配套 Qt 面板和协议适配器，分别依赖各自的公共接口，在线建链仍由现有软件负责。
- 正式仿真把三维数据放入地球上下文 `voxel_scene.equipment_visuals`。Qt 和 B/S 按快照 tick、时间和版本绑定。波束和视锥使用该 tick 的孔径，雷达采集按各脉冲的时刻求值，光电成像和雷达帧头按各自采样窗的中点求值。视口复用几何，只更新位置和方向。场景设计器从专题读取同一配置进行本地预览。

在已有装备配置的条目中，通过 `aperture.mount_id` 选择平台挂点。也可以直接用 `aperture.mount_object` 绑定一个已动画化的体素天线部件，其局部方向跟随部件姿态。挂点和轴使用各自的局部坐标。

```json
{
  "aperture": {
    "mount_id": "mast_upper",
    "position_m": [0, 0, 0],
    "look_at_m": [0, 0, -1],
    "scan": { "mode": "circular", "period_seconds": 4, "phase_deg": -15 }
  },
  "visual": {
    "model_id": "maritime-radar-1",
    "display_range_m": 28,
    "antenna_span_m": 1.8
  }
}
```

圆周扫描匀速旋转。往复扫描设置 `mode: "sector"` 和总扫角 `extent_deg`，周期为一个完整往返。两种模式的 `axis` 默认是局部 Y 轴。旧专题中的预览周期仍用于 `visual_only` 主题。光电视锥默认采用装备的水平视场角，垂直视场角由画幅计算。示意天线跨度可独立设置。

飞机航迹从场景或正式仿真发布的机位采样。透明条带垂直投影到当前体素地形或水面，缺少地表的区段只显示空中线。暂停时航迹、波束和视锥停在同一时刻，单步按新的场景状态更新。「台北近海 · 固定翼巡查与船载测深」专题包含飞机航迹示例。

装备可用 `visual.enabled: false` 隐藏该实例的三维效果。平台条目可用 `visual.flight_trail` 开关航迹，并用 `visual.trail_mount_id` 指向该平台 `mounts` 中的尾部挂点。实例设置会随仿真快照发布，Qt 与 B/S 使用同一安装点。B/S 的运行近景默认显示后端 Vulkan 画面。

在场景设计器或仿真主控打开 `config/topics/taipei-ship-visual-preview.vtopic.json`，可在台北近海查看 CG-57 的 SPS-49 旋转天线、绿色半透明主瓣和舰桥的两组彩色视锥。指定 `aperture.mount_object: "sps49-antenna"` 让雷达直接读取独立体素部件姿态。此专题采用 `equipment.visual_only: true`，发布平台、挂点和三维状态。显控连接「地球态势」取得世界租约后可运行或单步。地球测试程序可采集同机位截图并核对暂停、单步和几何缓存。

雷达体积显示回波链的距离门与方向图。近端和远端为到孔径等距的球面，标注单位是斜距。填充区采用方向图半功率内的角域，并受实际散射采样视场裁切。标注的 HPBW 是裁切前从一个半功率点跨到对侧半功率点的全角。当前余弦幂方向图在轴外单调衰减，副瓣未建模。距离门描述仿真采样区间，实际目标可探测性还受材料、遮挡、接收噪声和处理门限影响。专题数据用于仿真展示。

波束填充用同一体素快照上的 9 × 9 个角向几何射线裁切。每条射线在首个相交面停止，渲染在相邻采样的可见度间做平滑过渡，线框继续标出配置的距离门。运行中的雷达若发布地物散射，可显示最近有效 CPI 中最强已发布地物样点的斜距。该读数和方位、相对功率、帧号随 `radar_observation` 一起发布。三维十字放在当时的波束轴上作为距离参考，原始样点没有俯仰角。离线衍射剖面可独立检查地形阻挡后的损耗，现有回波链尚未加入衍射、折射与云层散射。

`visual.display_range_m` 与两个显示开角可继续配置光电视锥。雷达沿用采集配置中的 `range_min_m`、`range_max_m`、`beam_width_rad` 与散射采样视场。使用 `VSGRAYSIM_EQUIPMENT_SWEEP_CAPTURE=1` 可导出一圈 25 fps 原生画面和逐帧方位。

```bash
QT_QPA_PLATFORM=xcb VSGRAYSIM_EQUIPMENT_VISUAL_CHECK=1 \
  build/gui/sim_earth_gui_tests --scene-ocean-capture \
  build/equipment-model-visual/native
```

把环境变量换为 `VSGRAYSIM_RADAR_GROUND_VISUAL_CHECK=1` 可在台北地物雷达专题核对地形截断和实际 GPU 回波斜距。

平台和装备可各自声明 `model_id`。旧专题从平台类别或传感器波段解析默认型号。装备孔径可继续用 `mount_object`，也可用 `mount_id` 选择所属平台 `mounts` 中的命名坐标系。挂点的 `position_m`、`forward` 和 `up` 使用平台局部坐标，孔径的姿态再偏移一次。正式数据使用同一变换计算三维波束和传感器的实际采样孔径。

`voxel_scene.equipment_states` 发布设备型号、挂点状态、周期、曝光或积分时间。各项属于同一 tick 和状态修订。可选的 `equipment.state_connections` 支持平台运动状态 `platform_motion` 与装备挂载状态 `equipment_mount`。每条连接填写 `source` 和 `destination`，各含 `kind`（`platform` 或 `equipment`）和实例 `id`，再指定 `port`。收到的状态在 `voxel_scene.model_state_messages` 发布，含来源 tick、交付 tick 及有效期。当前端口用于状态交换，已有运动、设备控制与数据采集链路继续负责执行。

## 轻型飞行平台和定位真值

在场景设计器或仿真主控打开 `config/topics/taipei-civil-aviation.vtopic.json`。正式仿真可通过显控的「连接所选」获取世界租约。在「地球态势」选择对应平台可查看位置和平台遥测。

| 型号 | 运行方式 |
|---|---|
| `skywalker-x8` | Skywalker X8 飞翼、副翼和推桨的实际型号资产。按专题预设位姿推进，快照发布水平速度和升降率 |
| `3dr-iris` | 3DR Iris 机体和两种旋向的桨叶资产。专题机体保持预设悬停，四个旋翼按公共时钟转动 |
| `navigation-truth` | 平台附属 CPU 遥测设备，每个已提交场景步发布 WGS84 经纬度、椭球高、场景坐标速度和 tick |

定位设备在专题的 `equipment.navigation` 中声明。每项填写 `id`、`name`、`model_id` 和所属 `platform_id`，每个平台可声明一台。结果通过该平台的 `navigation` 字段发布，显控的「地球态势」显示经纬度和椭球高，仿真主控任务表显示采样周期。定位结果是场景真值。专题的固定翼和悬停是给定运动演示。原有雷达、光学、红外和 SAR 继续使用各自的采样链路。

## Falcon 9 与 SWOT 体素回放

打开 `config/topics/taipei-falcon9-swot.vtopic.json`。场景配置引用 Falcon 9 一级、二级、两半整流罩、SWOT 本体和两片太阳阵列。七个组件分别转换成体素对象，每块共享原体素场景的渲染、碰撞、场景读取和检查点接口。型号与资产来源见 [外观资产来源](../models/RealPlatforms/ASSET_SOURCES.md)。

画面依次展示发射台预备与离台、一级脱离和下降、两半整流罩脱离、SWOT 与二级分离、二级移出和太阳阵列展开。NASA/JPL 记录了 SWOT 在轨展开太阳阵列。台北专题使用压缩的演示时间和局部场景位置，二级表现为卫星释放后逐渐远离。[NASA/JPL 任务记录](https://swot.jpl.nasa.gov/resources/186/international-swot-mission-launches-from-vandenberg-space-force-base-launch-recap/) · [太阳翼展开实录](https://swot.jpl.nasa.gov/resources/187/swot-deploys-solar-arrays/)

`pose_track` 供预设运动的体素对象使用。每个关键帧含绝对场景秒、米制位置和归一化的 `rotation_xyzw`。固定步、碰撞子步与传感器的分数步按同一关键帧轨取样，首尾保持端点。检查点保存关键帧轨和当前步。场景时序可用正式主控播放与单步，地球测试程序可直接输出固定阶段机位。

```bash
QT_QPA_PLATFORM=xcb VSGRAYSIM_FALCON_SWOT_CHECK=1 \
  build/source-refresh/gui/sim_earth_gui_tests --scene-ocean-capture \
  build/real-platforms/mission
```
