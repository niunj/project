# 多用户场景设计、仿真与任务管理

## 分层与时间

| 层 | 模块 | 职责 |
|---|---|---|
| 产品 | Qt 场景设计器、网页 /design | 同一账号下编辑草稿、预览操作、保存和发布。以发布编号启动时固定场景布局。 |
| 产品 | Qt 仿真主控、网页 /simulation | 选择场景或已有实例，查看平台态势和控制状态。 |
| 产品 | vsgraysim_task_manager、网页 /manager | 只查询本账号任务，显示仿真时间、推进间隔、计算周期、后台进程、发布量与吞吐。按实例操作运行、暂停、单步、检查点、停止、恢复。 |
| 产品 | 原 Qt 显控、网页 /display | 绑定当前实例和在线平台，申请装备数据租约，显示装备产品。 |
| 接入 | tools/simulation_router.py | 可选。依据账号选定服务节点，转发控制消息、数据与视频流。 |
| 服务 | SimulationService、AccountDirectory、WebWorkspace、ModelLibrary | 验证身份，分隔可写工作区，管理发布、任务、进程、租约、代次和资源配额。 |
| 运行时 | SimulationEngineWorker、VoxelEquipmentSource | 一个运行实例一个后台进程，持有独立世界、固定步长和仿真时钟。按该实例已提交的状态生成平台、装备和显示数据。 |
| 引擎 | VoxelScene、WorldRuntime、传感器及渲染模块 | 管理几何、占用、碰撞、快照与采样。引擎不处理账号、浏览器或任务管理界面。 |

同一账号可有多个临时连接。服务端根据登录令牌确定账号，命令中的账号字段不能改变所有权。实例用节点、运行编号和代次共同识别。不同节点的 r1、不同实例的装备 1 都允许重名。客户端切换实例或代次后重新申请租约。服务重启后重新登录并刷新列表。

每次新建实例均先加载至暂停。凯库拉样板每步 0.02 仿真秒。运行以 1 倍速为上限，计算繁忙时顺延，保持每个物理步。一个实例暂停、单步、检查点落盘或等待测量队列时，另一个实例保留自己的进度。账号模式中运行命令在断开后继续有效。测量设备默认按需工作，也可配置持续运行、停用和具名后台需求。不同实例之间没有共享物理接触和相互探测。需要交互的平台应放入同一实例。

## 单节点启动

在仓库根目录运行。下文以已配置的无 VSG 构建目录为例，前端使用项目现有 Node 开发环境。

```bash
cmake --build build/no-vsg-product --target vsgraysim_launcher vsgraysim_sim_service vsgraysim_scene_designer vsgraysim_sim_control vsgraysim_control vsgraysim_task_manager -j 3
(cd web/sim-console && npm run build)
python3 tools/create_simulation_accounts.py "$HOME/.vsim-demo" alice bob
export VSGRAYSIM_ACCOUNTS_FILE="$HOME/.vsim-demo/accounts.json"
export VSGRAYSIM_NODE_ID=local01
export VSGRAYSIM_WORLD_WORKERS=2
export VSGRAYSIM_ACCOUNT_WORKERS=1
build/no-vsg-product/service/vsgraysim_sim_service --port 8765 --catalog config/service/kaikoura-projects.json
```

账号工具只创建新目录。服务只需摘要文件。将每个随机令牌通过独立的安全渠道交给对应用户，个人令牌不要放入源码、URL 或日志。令牌是高熵访问凭据，不能用普通密码替换。未设置账号文件时沿用受信任的本机单用户模式，任务管理器仅供查看。已配置但无效的账号文件会阻止启动。

不同浏览器会话分别访问 http://127.0.0.1:8765/design ，在登录框中输入各自的令牌。浏览器只在当前标签会话中保存令牌。可在任务管理页切换账号。Qt 使用对应用户的环境变量，例如在独立终端运行以下命令。

```bash
export VSGRAYSIM_SERVICE_URL=http://127.0.0.1:8765
export VSGRAYSIM_ACCESS_TOKEN="$(cat "$HOME/.vsim-demo/alice.token")"
build/no-vsg-product/app/vsgraysim_scene_designer --collaborate
build/no-vsg-product/app/vsgraysim_task_manager
```

选择凯库拉海岸，在智能部署框输入“多速率仿真示例”、“飞机雷达示例”或“船舶雷达示例”，检查目标、航点和传感器后提交，发布并运行发布版。两项示例的定义在 config/deployment/kaikoura-wing.json 和 kaikoura-ship.json。也可粘贴自己的 scene-deployment-v1 JSON。先添加目录目标，再对该目标设置 route 和 attach_sensor。重新提交 route 可替换航线。航线拥有初始位置，修改起点需修改航点。航点为东、上、南局部米制坐标。短程示例抵达终点后停止平移，时钟和按需采样继续。

## 统一工作空间与实时任务管理

浏览器入口为 `/` 或 `/workspace`，场景设计仍可从 `/design` 直接进入。Qt 启动器点击“在线工作空间”，或使用下列命令。登录时使用已有个人访问令牌，Qt 也支持从启动环境读取 `VSGRAYSIM_ACCESS_TOKEN`。令牌不写入跳转网址。

```bash
export VSGRAYSIM_SERVICE_URL=http://127.0.0.1:8765
build/no-vsg-product/app/vsgraysim_launcher --workspace
# 也可直接定位任务中心中的某次运行
build/no-vsg-product/app/vsgraysim_task_manager --run r1
```

- 工作空间读取服务已有的工程目录和当前账号下的草稿、发布版。选择草稿时按读取的版本号提交，遇到版本冲突需重新读取。选择发布版时按不可变快照编号提交。新实例完成初始化时处于暂停状态，监控订阅本身不会启动装备采样。查看实例后可进入任务管理、主控或显控。
- 任务中心显示世界节点资源、各装备节点的槽位和心跳、仿真步、推进间隔与计算周期 P95、分组与吞吐量。可按任务名、标识或节点过滤，选择任务查看依赖、下游、几何与回传字节数。浏览器的 P95 趋势保留本次打开页面期间最近 60 次运行样本，切换代次后清空。节点启用 NVIDIA 驱动查询时显示最忙 GPU 的利用率和单卡最大可用显存，两项可能来自不同设备。缺测显示横线。节点指标用于监控与新任务的分配排序。
- 账号网关继续以客户端会话选择服务。Qt 和 BS 通过 `GET /api/v1/monitor/stream` 订阅 SSE，凭据使用现有 `X-Client-Id` 请求头。每个会话只保留一条流，多个窗口各开会话。工作空间追加 `?view=workspace`，仅接收精简状态。旧的 `GET /api/v1/monitor` 保留用于单次查询。
- 普通监控帧由服务事件循环约每 300 ms 合并一次，命令完成时优先向同账号推送，任务中心可按 `last_ack.job_id` 确认结果。若连续命令覆盖回执或遇到断线，仍能查 `/jobs/{job_id}`。客户端不会自动重发操控指令。流按 18 秒或约 2 MiB 分段，重连直接获取最新快照。它不保证补发每个仿真步，不能代替装备原始数据流或回放记录。主控和显控原有的画面与装备数据通道保持不变。
- 从普通 Qt 启动器仍能打开原三款软件。工作空间不修改项目目录、成员权限或跨重启存储策略。需要多人隔离时启用账号文件。

### 联调验证

需已构建服务、Qt 启动器、任务管理器和浏览器资源，并准备 Python aiohttp、Playwright 及 Chrome。以下使用临时账号、临时网关和凯库拉原有陆地样板，无需对正式账号执行控制操作。

```bash
PYTHONPATH="$PWD/tools:$PWD/tests" python3 tests/kaikoura_workspace.py \
  build/no-vsg-product/service/vsgraysim_sim_service /tmp/kaikoura-workspace
```

工作空间将最近一次单步耗时和检查点写入耗时放在仿真时间的悬浮提示中。单步耗时包含推进和等待测量完成。检查点写入单独计时。联调输出 `times.json` 中的 `latencies` 从自动化开始点击计至另一页面观察到新仿真时间。`stages` 中的 `accepted_to_server_ms` 包含后台工作及调度等待，不能再与单步和写入耗时相加。`server_to_dom_ms` 从服务组包时间戳量至浏览器更新页面元素，不含屏幕绘制，仅适合同机时钟下比较。

## 主控、席位与协同编辑

浏览器主控订阅 `GET /api/v1/monitor/stream?view=control`。主控的推送包含可见实例的时钟、平台运动、授权范围、装备摘要和最近 12 条事件。画面和测量产品继续用原来的帧通道。Qt 本机主控读取原生快照，在“在线平台与控制”里定位、跟随、标记事件、授权和归档。在线任务管理从独立应用进入，事件驱动任务允许没有固定周期。

1. 在工作空间打开主控。选择平台后使用“定位所选”或“跟随平台”。WebGPU 地球还可以直接点目标标记。每个浏览器窗口各自控制相机。装备列表的“独立显控”打开对应实例、平台和装备，持有独立订阅租约。
2. 主控席在“协作席位”输入同一服务的账号，授予观察席或某个可控平台的操纵权。可控平台由世界进程发布，已编排固定航迹的平台不自动转为手动驾驶。每个受邀账号可以操纵一台平台。只有实例所有者能控制时钟、任务、归档和席位。受邀者可以观察该实例的所有装备数据并作事件备注。Qt 工作空间对受邀者和远程用户使用浏览器入口，避免将本机 IPC 目录交给其他账号。
3. 交接请求为 `POST /runs/{id}/seats`，携带 `expected_generation_id`、`expected_revision`、`account` 和 `platform_id`。平台号 0 表示观察，null 表示移出。交接时先等待已提交命令结束，服务在同一次更新内撤销不再有效的租约。旧版本请求返回冲突。移出后，已有视口、长等待和数据租约停止提供新内容。账号下多个窗口仍受互斥平台租约约束。
4. 通过 `POST /runs/{id}/events` 添加至多 120 字的备注，使用服务收到备注时的世界步。通过 `GET /runs/{id}/events` 读取当前代次最近 256 条事件。命令按实际回执步记录。重启实例创建新代次，不会回填上代事件。
5. 场景设计中展开“协同编辑 · 目标位置”，输入另一账号。受邀者在工作空间左侧打开共享工程。双方均可编辑局部东、上、南坐标，或在支持拾取的视口中 Alt 单击地表填入，再显式保存。撤销只提交上次移动的那个对象。其他客户端修改同一属性时保留当前输入并报告冲突，可重读后重试。不同对象沿用字段版本合并。发布、材质编辑、智能部署和启动仍归原账号。授权仅在当前服务进程内有效，保存的数据归工程所有者。这个功能通过原有草稿服务实现，不提供跨站点的 OpenUSD 图层协同。

### 实验归档、回看与分支

暂停并等待回执后，在主控输入名称归档。若刚修改平台或装备，先点击“保存检查点”。工作空间的“实验归档”可以浏览、播放、对照和删除个人记录。对照仅使用同工程版本、同步号、同仿真时间、同平台号及名称的样本。坐标差值来自局部米制坐标。请在对比前确认模型和场景配置相同。未采样时不会插值。

每个代次保留最近 600 份平台状态。连续推进时按至少 0.5 仿真秒采集，暂停、状态切换和单步另行记录。回看只展示状态和事件，未录制原始装备流或逐帧三维视频。时间滑块不改变运行实例。分支从归档时的完整检查点启动，拥有新的实例号、代次、时钟和设备租约，不能从任意采样步恢复。

归档列表、详情及删除使用 `/api/v1/archives`、`/api/v1/archives/{id}`。向 `/api/v1/runs/{id}/archives` 提交名称和代次创建归档。在原创建实例接口提交 `project_id`、`published_revision_id`、`archive_id` 创建分支。服务在 Qt 用户数据目录 `experiments/<账号>` 下保存状态和事件，并为原子替换的检查点、策略和已部署装备配置建立硬链接，再原子发布目录。每账号至多 32 份。需支持硬链接且工作目录和归档目录同一文件系统，跨文件系统时明确报错。启动分支仍需要相同版本的工程和依赖资产，未打包整个工程，也没有跨引擎版本复现保证。

### 复测主控与协作

以下测试使用两个临时账号，在凯库拉陆地分区启动真实服务，检查操纵权、独立子窗口、编辑冲突、原生画面、归档和服务重启。Qt 验证需要已启用正式程序验证入口和可用显示环境。省略两个环境开关可单独验证服务协议。

```bash
VSIM_OPERATIONS_QT=1 VSIM_OPERATIONS_BROWSER=1 PYTHONPATH="$PWD/tools:$PWD/tests" \
  python3 tests/kaikoura_operations.py build/no-vsg-product/service/vsgraysim_sim_service /tmp/kaikoura-operations
```

## 分布式部署

每台计算机运行同一版服务、引擎、场景资源和前端构建。每个账号固定分配到一台服务节点。每台服务只持有本节点的账号摘要。网关只需各节点的摘要文件，令牌由客户端持有。节点服务绑定回环地址，远程连接通过受控隧道转到网关所在机器的不同本地端口。每个客户端也可通过隧道将网关映射到自己的本机端口。网关使用 Python 3 和 aiohttp。

```json
{
  "nodes": {
    "air": {"port": 8766, "accounts_file": "air/accounts.json", "native_ipc": true},
    "sea": {"port": 8767, "accounts_file": "sea/accounts.json", "native_ipc": false}
  }
}
```

```bash
python3 tools/simulation_router.py "$HOME/.vsim-router/nodes.json" --port 8765
```

仅当 Qt 显控与计算进程能访问同一本机 IPC 目录时启用 native_ipc。远程节点从 Qt 任务管理器打开浏览器显控，浏览器需自行登录。网页服务和网关均只接受本机同源访问。网关不提供公网 TLS、组织级身份管理或系统账户隔离。管理员应使用独立系统账号和受保护的运行目录。节点下线返回不可用，避免把旧命令误投给另一节点上的同名实例。世界进程仍固定在服务节点上。单个世界内部的装备分组可按下文的 P1 方案独立分配和接管。

## 操作与限制

- POST /api/v1/sessions 使用 Authorization Bearer 取得临时连接号。后续请求使用 X-Client-Id。GET /api/v1/monitor 返回当前账号实例、计算任务和调度信息。服务器同时校验实例所有权、代次和控制租约。控制权限按命令短时持有，设备数据采用独立可续租订阅。
- 停止保存检查点并释放后台进程，恢复创建新代次并暂停。停止后显式关闭实例会删除其临时恢复数据。草稿和发布记录保存在用户数据目录，运行记录和检查点在服务临时目录内。原实例的临时恢复限于同一服务进程。已手动归档的实验可在服务重启后创建新的分支实例。
- 每节点通过 VSGRAYSIM_WORLD_WORKERS 限制并行世界数，VSGRAYSIM_WORLD_LOADS 限制同时加载数。多账号时 VSGRAYSIM_ACCOUNT_WORKERS 默认给其他账号留一个运行槽，最少允许一个。超额任务排队，调度器可先接纳其他账号。仅有一个运行槽时不能同时运行两个世界。
- 平台运动和场景时钟的发布量等于世界步数，装备量为实际发布帧数。发布率按墙钟增量计算。推进间隔 P95 包含等待，计算周期 P95 是发生推进的工作循环耗时。两项均不代表渲染帧率。画面帧、设备采样与状态刷新异步，分别带时间戳。
- 凯库拉目录显式开启 coastal_radar_preview。该模式只接受 P0 脉冲雷达，每个脉冲采样九条射线，按照实时挂点与地形、体素和海面首交点形成相对幅度和相位，使用配置的采样率和噪声。浏览器显示首脉冲最多 512 点。该预览用于时序与链路联调，未标定 RCS、海杂波、云雨传播和多径。挂点、航线均为示例设定，CG-57 使用 RadarRig/hull.obj 船体。原 GPU 陆地测量链路的介质限制保留。
- 场景编制对象上限为 320，独立碎块上限仍为 256。模型纹理和地形影像各自检查 128 MiB 限额。体素数量、网格顶点、碰撞步长仍受各自预算限制。已发布的部署快照校验模型和部署目录摘要，使用旧目录的快照可能需要复核并重新发布。

## 同一世界内的任务调度

凯库拉新草稿使用“多速率仿真示例”可加载 `config/deployment/kaikoura-multirate.json`，其中包含两条航线和两个独立设备。提交、发布并运行后，在任务管理器查看阶段及统计，在显控选择相应设备。已经添加过同名目标的草稿请使用另一组目标编号。部署目录内容参与发布校验，旧版本可能需要重新发布。

| 层级 | 实现 | 输入与输出 |
|---|---|---|
| 场景编制 | VoxelDeploymentAdapter | 从型号目录读取航迹响应类型，保存到姿态轨迹和检查点 |
| 世界所有者 | VoxelEquipmentSource、VoxelScene | 先预测各轨迹，再并行计算风浪响应。所有者统一写入姿态，执行原物理子步，发布后才允许采样 |
| 计算执行 | task_runtime/InstanceTasks | 每实例按 CPU 配额启用有限数量的常驻辅助线程。单工作项直接在所有者执行，阶段之间等待所有任务完成 |
| 采集时序 | Cadence、SensorRuntime | 复用同一个 PeriodicTimeline，按起点和采样序号计算纳秒时刻。测深仪在实际到期时插值取样，海岸雷达按脉冲开始时刻取样，各进程使用同一时刻和版本的只读世界状态 |
| 显示发布 | LocalCloudField | GPU 演化和读回保留在原线程，账号模式运行中异步校验并原子写入一个云场副本。显示可短暂使用上一份完整云场，field_tick 标识实际版本，暂停与单步等待最新版本完成 |
| 产品层 | Qt 和浏览器任务管理器 | 阶段显示最近 600 个有效步的 P95、累计工作项和峰值分片数。设备显示的是发布帧数。场景时钟和云场版本独立标注 |

阶段计时只覆盖该阶段的执行区间。独立装备进程的 P95 统计产生产品的请求往返时间，包含子进程插值、计算和本机通信，首次启动及排队单独计量。峰值分片数表示调度时拆分的工作份数，不表示每个线程都同时占满 CPU。平台运动仍使用规定航迹与风浪响应，未增加飞行动力学求解器。

| 目录配置 | 类型 | 每帧周期 | 特点 |
|---|---|---|---|
| coastal-lfm-preview | 线性调频 | 80 ms | 32 个复包络样本，标称带宽 12 MHz |
| coastal-phase-preview | 二相编码 | 100 ms | 7 个码片，每片 2 个采样，标称码率 7.5 MHz |
| survey-swir-30 | 短波 | 1/30 s | 积分 4 ms |
| survey-mwir-25 | 中波 | 1/25 s | 积分 8 ms |
| survey-lwir-60 | 长波 | 1/60 s | 积分 6 ms |

两种波形限显式海岸 CPU 预览。超出快时间门的尾部截断，使用复基带单位峰值包络，设备收到原始采样。当前 GPU 等效脉冲后端会拒绝这类配置，避免静默退回单采样脉冲。三种红外配置用于现有 GPU 可支持的陆地场景，尚不能与海岸预览在同一实例运行。参数为测试设定。

GPU 进程保留每个物理步的世界真值。队列容量大于 1 时，无采样到期的连续描述符最多暂存 3 步，与后续一步合并传输。采样到期、订阅变化、几何版本变化、暂停及恢复检查点构成提交边界。监控接口的 measurement_pipeline 返回 truth_ticks、rpc_batches 和 staged_ticks，分别表示已处理的真值步数、推进请求批数和暂存的真值步数。物理时间仍以 1 倍为上限。

## 装备计算进程

正式服务按实例创建装备分组。配置 `VSGRAYSIM_MEASUREMENT_WORKERS` 可以调整每个世界的分组上限，默认为 2，允许 1 至 4。配置 1 时所有装备在一个子进程中按各自的时钟工作。直接嵌入引擎的原有调用仍可使用进程内模式。

- `task_runtime/MeasurementPlan.h` 只处理装备编号、类型、负荷和分组数。根据每秒像素或快时间样本数量估算负荷，优先放置大任务。估计值不代表实际 GPU 用时。分配顺序与设备在配置文件中的排列无关，每台设备仅分配一次。一个代次中分组固定，保持曝光历史和跨步脉冲状态。
- `VoxelEquipmentProcess` 为各组维护独立子进程、收发线程和有界队列。世界进程按有效计算需求启动分组，在每步发布后一次性冻结姿态和几何引用。各组只读同一版世界数据，独立保留历史并按采样时刻插值。海岸预览每步计算脉冲，陆地 GPU 允许合并未到期的步。单个分组无法继续接收时，所属实例等待，保持时间顺序。没有有效需求的分组空闲约 5 秒后可回收。
- 任务携带实例代次、分组号、子进程启动序号、请求序号、操作、世界步、状态版本和几何版本。子进程校验任务和所属装备，回传任务标识及原有二进制产品。世界进程复核平台、设备、采样时刻、帧号和几何版本，并按当前计算需求发布。暂停、单步、检查点和几何换版等待所有组处理完此前任务。装备进程故障会撤销该分组未确认的结果，独立重试。世界进程本身故障时仍需从实例检查点恢复。
- 本机节点账本在启动前限制分组数，进程启动时再申请实际配额。海岸读者按 1 个 CPU 槽和 2048 MiB 内存估算，陆地 GPU 进程按 1 个 CPU 槽、512 MiB 内存和 512 MiB 显存估算。配额是准入估值，不是操作系统硬上限。各进程分别解码几何，可能占用多份 RAM 和显存。并发启动竞争导致最终配额不足时，实例会报告错误。
- Qt 和网页使用同一套监控快照格式。装备行显示分组和 PID，进程行显示完成步、队列、RSS 和往返 P95。`measurement_pipeline.truth_ticks` 是各进程处理步数之和，世界步数看 `clock.tick`。跨进程取同步边界使用所有已分配进程的最小完成步。RSS 含共享页面，其总和不能等同于系统独占内存。
- 默认使用本机子进程。配置 `VSGRAYSIM_MEASUREMENT_HUB` 后，`distributed_workers` 表示服务启用分布式装备通道，在线状态与容量看 `scheduler.cluster`。按账号路由世界和在世界内调度装备可以独立启用。

## P1 同一实例跨节点计算

世界进程是唯一时钟和真值所有者。它负责平台运动、碰撞、快照发布、需求和结果提交。装备分组通过本机专用 Unix 套接字提交给 `tools/measurement_cluster/hub.py`。每台计算机上的 `agent.py` 主动注册，每个槽发起一次阻塞领取。调度器按队列顺序选择与计算后端和可用内存匹配的任务。一个槽独占一条有序连接和一个原生 `--measurement-worker` 进程，保持连续曝光、脉冲和姿态历史。多槽可以位于同一台机器。需要三个设备分开时将世界分组数设为 3，并在三台机器各提供一个槽。

### 部署

使用 Linux、Python 3.10 及以上版本和相同的原生服务发行包。控制机的协调器和仿真服务由同一系统用户使用同一个可执行文件启动。计算机部署相同的程序、动态库、着色器和兼容驱动，程序文件 SHA-256 必须相同。二进制摘要不校验独立的着色器和驱动。更新程序时停止服务并重启协调器和代理。代理不需要挂载控制机的场景目录。

控制机首次部署时为每个可信节点生成独立凭据。示例只在目录不存在时创建。单个节点只接收自己的 token 文件，使用受保护的渠道分发，保留权限 0600。不要将这些文件写进仓库、浏览器、服务日志或命令行参数。

```bash
python3 - <<'PY'
from pathlib import Path
import secrets, json, os
os.umask(0o077)
d=Path.home()/'.vsim-compute'
d.mkdir(mode=0o700)
keys={n:secrets.token_hex(32) for n in ('gpu-a','gpu-b','gpu-c')}
(d/'nodes.json').write_text(json.dumps(keys))
for n,k in keys.items():
    (d/(n+'.token')).write_text(k)
PY

d="$HOME/.vsim-compute"
python3 tools/measurement_cluster/hub.py --socket "$d/hub.sock" --credentials "$d/nodes.json" \
  --service build/no-vsg-product/service/vsgraysim_sim_service --port 8871
```

在控制机另一个终端按前文配置用户，再启动正式服务。未设置环境变量时不需要 Python 协调器。已启用时遇到容量不足或离线会明确报告故障，避免绕过集群配额在世界机抢占 GPU。

```bash
export VSGRAYSIM_MEASUREMENT_HUB="$HOME/.vsim-compute/hub.sock"
export VSGRAYSIM_MEASUREMENT_WORKERS=3
build/no-vsg-product/service/vsgraysim_sim_service --port 8765 --catalog config/service/kaikoura-projects.json
```

每台计算机从本机建立经过主机身份校验的 SSH 隧道，在另一个终端启动代理，将 `gpu-a` 和对应文件替换成该机的节点名。控制机和计算节点都只访问回环 TCP 端口，跨机必须使用受保护隧道。协议自身不加密，不能把该端口暴露到局域网或公网。仅向受信任的计算机分配任务，节点可读取场景与计算结果。

```bash
ssh -N -o ExitOnForwardFailure=yes -L 127.0.0.1:8871:127.0.0.1:8871 user@controller
# 另一终端
python3 tools/measurement_cluster/agent.py --node gpu-a --token-file "$HOME/.vsim-compute/gpu-a.token" \
  --work-dir "$HOME/.vsim-compute/jobs" --service build/no-vsg-product/service/vsgraysim_sim_service \
  --port 8871 --backend vulkan --slots 1
```

### 数据与故障边界

- 代理声明 `vulkan`、`coastal_preview` 或 `both`，每秒报告内存。槽数按实际 GPU 和内存容量配置，可用时报告 NVIDIA 显存和负载，仍不做跨代理显存预留。普通 GPU 测量仍沿用原有陆地限制。
- 初次分发几何清单和引用的体素组件。每个文件校验 SHA-256，保存在本次领取独占的临时目录。新版几何只发变化的组件和清单。常规步发送姿态变化、世界步和版本号。每批快照最多 256 MiB、2049 个文件，每次回传最多 64 MiB、单件 16 MiB。超过边界报错。可视分页目录与本机显示用云场不通过测量协议传送。
- 每次领取使用独立随机租约。回传按租约、代次、分组、启动序号、请求序号、步号、版本和装备归属校验。图像与 IQ 使用原生二进制编码。Qt、浏览器继续访问同一账号下的正式服务。任务行的 `snapshot_bytes` 只统计本次领取的几何文件字节，`result_bytes` 统计二进制产品，不含控制消息和隧道开销。
- 心跳间隔 1 秒，超时 4 秒，连接断开立即撤销。没有可用槽时单次排队上限 10 秒。首次远程启动总等待上限约 240 秒，普通计算响应等待 30 秒。控制连接和计算连接分开，取消时关闭旧通道。按已有重试策略从当前快照恢复，未完成的数据窗口由 `skipped_steps` 等字段提示，不补造中间帧。没有备用槽或反复失败时需要运维介入。协调器是单点，世界进程仍通过已有检查点恢复。
- Qt 和网页任务管理器显示在线节点数、在用槽位、排队数及装备对应的节点和进程号。标题悬停查看节点心跳。远端 PID 只在对应节点有意义。监控只共享节点容量概况，任务和产品查询仍按账号隔离。

### 计算节点分配与维护

调度器排除没有空闲通道、后端不匹配、已知内存余量不足、心跳超过 3 秒或进入维护的节点。优先选择在用槽位比例低的节点，其次参考负载、可用内存或显存、累计分配次数。指标缺测时使用中性估计。仅影响新领取的任务，运行中的计算组不会自动迁移。多进程共用同一物理 GPU 时仍需人工配置合理槽位。

协调器每半秒读取套接字路径追加 `.drain` 的文本文件，节点名用空白分隔。由本地运维人员维护该文件，建议以原子替换更新。文件不存在时取消维护，非法名称或读取失败保留上一份有效名单。维护中的节点继续执行已有任务，停止领取新任务。Qt 任务中心标题提示和网页节点卡显示维护状态及累计分配数。

### 本机隔离验证

```bash
python3 tests/measurement_cluster_protocol.py
PYTHONPATH="$PWD/tools:$PWD/tests" VSIM_CLUSTER_LANES=3 VSIM_TEST_BROWSER=1 \
  python3 tests/kaikoura_cluster.py build/no-vsg-product/service/vsgraysim_sim_service /tmp/kaikoura-cluster
```

默认两个计算代理，设置 `VSIM_CLUSTER_LANES=3` 后每台装备单独运行。另起一个备用代理，通过暂停原代理心跳验证接管和旧节点重连。默认在世界暂停时注入故障，设置 `VSIM_CLUSTER_LIVE_LOSS=1` 可在世界运行中注入故障。启用浏览器检查需要 Playwright 和 Chrome。测试数据来自凯库拉陆地 200 m 区块，关闭海洋和体积云，沿用源场景物理单元。测试不覆盖真实网络延迟、不同 GPU 或跨主机吞吐量。

## 单实例内的装备任务控制

Qt 任务管理器和网页 `/manager` 的装备任务栏控制所选雷达、红外或光学测量流。平台运动、云和物理阶段仍由世界所有者统一推进。声呐测深、导航真值和纯展示设备不属于测量分组，界面不会为它们提供这些按钮。

| 操作 | 含义 |
|---|---|
| 按需 | 有效的显控数据订阅或任意具名后台需求均可触发测量。释放一个使用者不会取消其他使用者 |
| 持续运行 | 无需显控订阅。设备仍需上电，世界暂停时不采样 |
| 停用 | 屏蔽所有采样需求，保留使用者登记。没有其他活动流的分组可以立即回收 |
| 重启 | 清理该流的旧采样窗口并切到持续运行。共享进程中的其他有效流继续工作。独占进程或已锁定的故障组重新创建子进程 |

世界每步按运动、环境响应、物理、发布顺序执行。零工作项阶段也标记完成。世界所有者检查发布步号，测量进程只消费已发布的只读快照。装备按真实时间窗生成数据，暂停和检查点等待可用分组排空。监控中 `depends_on` 为固定的阶段依赖，`completed_tick` 为进度，`task_revision` 表示本代次内的策略变更序号。世界状态不会等待丢失的观测重新生成。仅适用于当前观测型测量，不能把该降级策略直接用于必须反馈给动力学的控制任务。

### 控制接口

持有实例的 `run_control` 租约后向 `POST /api/v1/runs/{run_id}/commands` 提交请求，沿用代次校验和异步作业确认。请求可带 `Idempotency-Key`。作业成功表示世界已应用策略，首个完整曝光或脉冲组还需等待采样窗口。

```json
{
  "command": "equipment_task",
  "expected_generation_id": "<generation_id>",
  "control_lease_id": "<lease_id>",
  "equipment_id": 2,
  "action": "require",
  "consumer": "automation/survey"
}
```

`action` 支持 `start`、`auto`、`stop`、`restart`。后台调用方使用 `require` 或 `release` 配合 `consumer` 登记或释放需求。名称采用 `automation/名称`、`recording/名称`、`platform/名称` 或 `equipment/名称`，名称只用 ASCII 字母、数字、下划线、点和短横线。每台设备最多 64 个去重使用者。使用者由发起任务的控制方显式释放。登记只影响计算需求，数据读取仍需独立的数据租约，也不会自动创建录像或记录文件。

策略和具名需求随本服务内的检查点恢复，临时显控租约必须重建。故障组按 250、500、1000 ms 最小间隔重试，连续第 4 次故障会停在 `fault`，需要人工重启。正常处理 30 秒后重置连续失败计数。监控保留历史故障次数、最近错误、失败步和跳过步数。恢复时从当前快照开始，缺失区间不回填，跨故障边界的非完整采样窗不发布。故障隔离单位是计算分组，同组内的多台装备会同时受到进程故障影响。

### 复测

以下测试使用独立临时账号和凯库拉陆地分区。故障测试只结束核实过父进程及命令行的测试装备子进程。打开浏览器测试需提供 Playwright 和 Chrome。

```bash
ctest --test-dir build/no-vsg-product -R '^(p0_task_runtime|p0_resource_scheduler|subscription_client_leases|world_runtime_publication)$' --output-on-failure
VSIM_TEST_FAULT_LIMIT=1 VSIM_TEST_BROWSER=1 python3 tests/kaikoura_task_lifecycle.py build/no-vsg-product/service/vsgraysim_sim_service /tmp/kaikoura-lifecycle
VSIM_DUAL_MODE=land VSIM_TEST_BROWSER=1 python3 tests/kaikoura_dual_display.py build/no-vsg-product/service/vsgraysim_sim_service /tmp/kaikoura-dual
```

## 验收

```bash
VSGRAYSIM_MEASUREMENT_WORKERS=1 VSIM_TEST_STEPS=250 python3 tests/kaikoura_instance.py build/no-vsg-product/service/vsgraysim_sim_service /tmp/kaikoura-instance
VSIM_TEST_STEPS=250 VSIM_TEST_BROWSER=1 python3 tests/kaikoura_instance.py build/no-vsg-product/service/vsgraysim_sim_service /tmp/kaikoura-instance-ui
python3 tests/kaikoura_accounts.py build/no-vsg-product/service/vsgraysim_sim_service /tmp/kaikoura-users
python3 tests/kaikoura_distributed.py build/no-vsg-product/service/vsgraysim_sim_service
python3 tests/kaikoura_distributed.py build/no-vsg-product/service/vsgraysim_sim_service --browser --output /tmp/kaikoura-ui
```

浏览器检查需要 Node 可加载 Playwright，CHROME_BIN 可指定本机 Chrome。测试使用临时账号和临时服务目录。双节点测试在一台主机执行，分别启动两个服务及各自的后台进程，验证同名任务分流、Qt 任务表、浏览器控制、雷达曲线、原生 Vulkan 帧和单节点离线后的另一实例推进。
