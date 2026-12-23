# 多用户场景设计、仿真与任务管理

## 分层与时间

| 层 | 模块 | 职责 |
|---|---|---|
| 产品 | Qt 场景设计器、网页 /design | 同一账号下编辑草稿、预览操作、保存和发布。以发布编号启动时固定场景布局。 |
| 产品 | Qt 仿真主控、网页 /simulation | 观察共享世界，定位与跟随平台，控制时钟和运行环境，查看资源摘要。 |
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
export VSGRAYSIM_NODE_ID=local
export VSGRAYSIM_WORLD_WORKERS=2
export VSGRAYSIM_ACCOUNT_WORKERS=2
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

## 统一仿真大厅

服务默认读取 `config/service/kaikoura-projects.json`。旧部署没有这份目录时回退到 `config/service/projects.json`，也可用 `--catalog` 显式选择。大厅中凯库拉晴天和中雨共享地形与部署方案，各自有一个活动世界。单机保留节点名 `local` 或不设节点名，两个世界都可启动。若同一账号要同时启动两场，需至少两个世界槽和两个账号槽。

| 场景 | 分布式宿主 | 初始 UTC | 初始环境 |
|---|---|---|---|
| 凯库拉 · 晴天 | air | 2026-12-21 21:00 | 25 °C，风速 3 m/s |
| 凯库拉 · 中雨 | sea | 2026-12-21 19:00 | 16 °C，风速 8 m/s，雨量由引擎天气预设决定 |

1. 在大厅选择共享场景。首位启动者持有主控席。其他已获该节点访问权限的账号加入观察席，最多 16 个协作席。再次进入沿用账号已有的席位。成员数表示持有席位的账号数，关闭标签不会立即退席。
2. 主控在三维主控的席位管理中将平台分配给成员。示例部署 `config/deployment/kaikoura-lobby.json` 包含可操控的 X8、CG-57 和两台预览雷达。平台运动、 UTC、天气和装备使用同一世界时间。成员可退出协作。被主控移除的成员需由主控重新授权。
3. 对两个场景分别打开主控或显控。浏览器在新标签中按节点和实例定位，控制命令继续校验实例代次和租约。多节点 Qt 大厅按节点启动原 Qt 仿真主控，远程显控及管理入口仍可通过浏览器进入。个人实验继续走原有草稿或发布版本流程。
4. 场景目录固定初始环境与部署。加入时不接收环境覆盖，主控可以在运行中干预本实例的环境。异常世界保留位置等待恢复，已停止的世界释放位置。如果同场景有新世界，旧实例不能同时恢复。网关故障时不会把操作投递给同名的其他世界。

`GET /api/v1/lobby` 返回当前节点对当前账号可见的场景。`POST /api/v1/lobby/{scenario_id}/join` 接收空对象，响应 202 并给出 `created`、`role`、`run_id` 和 `generation_id`，首次启动另含初始化任务编号。协作成员通过 `POST /api/v1/runs/{run_id}/leave` 提交 `expected_generation_id` 退出。各节点的 `monitor/stream?view=workspace` 推送场景和本账号席位。大厅只订阅摘要，打开主控或显控后才创建对应视口。

本机双节点验收需要浏览器构建产物、Playwright 和 Qt 启动器。去掉 `LOBBY_UI=1` 可仅验证服务。

```bash
QT_QPA_PLATFORM=offscreen CHROME_BIN=/usr/bin/google-chrome LOBBY_UI=1 \
  python3 tests/kaikoura_lobby.py build/no-vsg-product/service/vsgraysim_sim_service /tmp/kaikoura-lobby
```

### 用户场景上线与下线

1. 在 Qt 在线场景设计器或浏览器场景设计中保存编辑，选择“发布草稿”，再点“上线到大厅”，输入名称。已有发布版也可以在大厅的场景工程中选中具体发布版本，再点“上线到大厅”。未发布的修改不会进入大厅。
2. 上线只在当前连接的后台节点登记一个场景。获准访问该节点的用户均可看到发布者、版本和名称。不同账号允许同名，同一账号在同一节点内不能重复命名。服务使用不可变编号定位场景，不将名称拼进文件路径。首位启动者持有主控，发布者仍负责目录管理。
3. 在大厅选中自己的共享场景即可改名或下线。改名只修改目录显示名，既有实例沿用启动时名称。下线立即停止新的大厅加入，现有实例仍可在本节点实例列表访问，也能从检查点恢复。原发布版本可再次上线并取得新编号。内置目录条目不开放修改。

后台将上线记录和冻结的布局快照原子写入 `$VSGRAYSIM_STATE_DIR/<服务命名空间>/listings/pub-<UUID>.json`，默认父目录与实例持久化共用应用数据目录下的 `live-v1`。目录由服务持锁管理，命名空间取决于工程目录文件路径、节点名称和账号文件路径。匿名临时端口需显式指定持久化父目录。多个账号应启用账号文件，匿名本机模式共用一个身份。不复制大地形、模型及贴图，启动时复核原发布版本的基底摘要，仍需在宿主上保留对应资源。节点间不自动复制目录。

| 操作 | 服务接口 | 输入 |
|---|---|---|
| 上线 | POST /api/v1/lobby | name、project_id、published_revision_id、layout_snapshot_id |
| 查询 | GET /api/v1/lobby | 仅返回可见信息，含 publisher、can_manage、listing_revision |
| 修改大厅名称 | POST /api/v1/lobby/{scenario_id}/rename | name、expected_revision |
| 下线 | POST /api/v1/lobby/{scenario_id}/offline | expected_revision |

改名与下线的 `expected_revision` 使用最近读取的 `listing_revision`。版本冲突返回 409，其他账号修改返回 403。服务从登录会话获取发布者，不接受客户端指定后台目录、发布人或其他账号的私有快照。

双账号凯库拉复测使用隔离的临时后台目录。Qt 测试使用正式大厅窗口，浏览器使用 Playwright 和 Chrome。

```bash
b=build/no-vsg-product
cmake --build "$b" --target vsgraysim_sim_service vsgraysim_launcher vsgraysim_scene_designer vsgraysim_lobby_views_test
(cd web/sim-console && npm run build)
CHROME_BIN=/usr/bin/google-chrome VSIM_PUBLICATION_UI=1 python3 tests/kaikoura_publications.py "$b/service/vsgraysim_sim_service"
```

### 全局观察和主控干预

Qt 在大厅打开仿真主控，或执行 `vsgraysim_sim_control --service-run r1 http://127.0.0.1:8765 air`。最后一项是网关节点名，单节点直连可省略。保留显式 `--native-preview` 供本机原生视口诊断。BS 使用 `/simulation?run=r1&node=air`。两端都支持地球、局部视图、自由漫游、平台定位和跟随。暂停时仍可移动相机。操作平台请进独立显控。

- Qt 通过 `GET /api/v1/runs/{run}/director` 读取精简状态，浏览器用 `monitor/stream?view=control` 接收同一投影。主控和观察席都能读取当前世界时间、天气和资源摘要。节点 CPU、GPU 是节点负载，任务数和完整仿真周期 P95 属于当前实例。缺测时显示横线。进程重启和调度仍归任务管理中心。
- 两端向 `/api/v1/views` 申请独立视口，使用已鉴权的实例和代次。后台按同一实例的状态文件和资源版本复用 Vulkan 场景，独立分配相机、编码通道与会话。同一渲染组最多 6 个视口，可用数量仍受节点预算限制。关闭或者移除席位会释放相应会话或在超时后回收。私有编辑草稿不跨账号共享。Qt 使用 JPEG，浏览器协商 H.264 或 JPEG。
- 帧带有 `X-Sim-Tick` 和 `X-Snapshot-Revision`。暂停时修改环境可以保留仿真步，增加快照版本。判断画面是否追上状态应对照两项。连续运行中显示可能落后于世界时钟。
- 主控席持有有效 `run_control` 租约才能向 `POST /api/v1/runs/{run}/commands` 提交 `set_weather`。提交实例代次、租约和独立的环境版本。服务校验授权及参数，世界进程在整步之间再次核对版本，在场景拥有线程提交并发布。返回 202 后用 `/jobs/{job_id}` 查看成功、失败和实际生效步。界面只根据确认状态更新。
- `arguments` 至少提供 `preset` 或 `temperature_c` 之一。单独调整气温保留当前采样的其他气象参数。预设自带气温，可另给摄氏温度覆盖，范围为 −80 至 60 °C。可选 `duration_s` 为 0 至 3600 仿真秒，默认立即生效。暂停不推进过渡。新指令取代未完成和未来的天气计划，沿用 SceneWeather 的 256 条过渡限制。场景原件保持不变，检查点保留天气曲线和干预版本。气温是环境输入，物体内部传热和各装备在恶劣天气下的测量标定需分别验收。

```json
{
  "command": "set_weather",
  "expected_generation_id": "<generation_id>",
  "control_lease_id": "<lease_id>",
  "expected_weather_revision": "0",
  "arguments": {"preset": "snow", "temperature_c": -3, "duration_s": 30}
}
```

凯库拉双账号验证需要 Qt Test、Playwright、Chrome 和可用的 Vulkan 设备。构建网页后运行以下命令。自动化 Qt 程序使用正式主控窗口类，测试输入通过 Qt Test 发送。

```bash
b=build/no-vsg-product
cmake --build "$b" --target vsgraysim_sim_service vsgraysim_sim_control vsgraysim_director_ui_test
QT_QPA_PLATFORM=offscreen DIRECTOR_UI=1 python3 tests/kaikoura_director.py "$b/service/vsgraysim_sim_service" /tmp/kaikoura-director
python3 tests/kaikoura_restart.py "$b/service/vsgraysim_sim_service"
```

### 主控资源明细与双视口验收

主控席打开“计算资源 → 节点、进程与装备明细”。Qt 从实例的 `director` 接口读取，浏览器从 `monitor/stream?view=control` 接收同一个 `resource_details` 投影。按实例和代次缓存 400 毫秒。观察席和操纵席仅收到摘要。集群负载是整机值，进程与装备只统计当前世界。计算代理在同一主机运行时不可叠加各节点利用率。

- 节点显示本机或代理心跳、CPU 和 GPU 利用率。装备节点的耗时取最慢装备进程的 P95，吞吐量按发布份数求和。只有世界推演的节点显示仿真周期和步数。
- 进程以节点、PID 和工作类型区分。世界推演列出仿真周期，装备进程同时给出计算和往返 P95。渲染计时包含准备与回读，编码计时来自编码进程。渲染和编码吞吐取最近两秒服务收到的不同提交与编码帧，不代表显示器刷新率。
- 仿真和装备的吞吐按约一秒墙钟差分，耗时统计最多保留 600 个样本。装备只统计实际产生该通道产品的批次。同批次合算会标为“含共享批次”，不能直接相加或当作独占 GPU 耗时。更换计算进程后重建计时窗口，未实测时显示 —。
- 相同世界快照、相机、输出路径和可视参数允许合并一对渲染请求。JPEG 共享只读映射画面，H.264 可使用独立外部表面。各视口保留独立摄像机、拾取、授权和编码。剖切、独立观察轨迹及不同相机不合并。暂停时同一步内的天气版本变化优先于静态画面细化。

```bash
b=build/no-vsg-product
svc=$b/service/vsgraysim_sim_service
QT_QPA_PLATFORM=offscreen DIRECTOR_UI=1 DIRECTOR_NODES=1 python3 tests/kaikoura_director.py "$svc" "$b/p2-verify/ui"
QT_QPA_PLATFORM=offscreen DIRECTOR_BENCH=1 python3 tests/kaikoura_director.py "$svc" "$b/p2-verify/measure"
QT_QPA_PLATFORM=offscreen python3 tests/kaikoura_cluster.py "$svc" "$b/p2-verify/cluster"
```

第一组使用两个账号、本机隔离的两个代理和大厅海岸预览雷达。第二组从提交天气命令计到两个 JPEG 视口都收到对应快照，随后运行双雷达并记录十秒交付。第三组单独验证真实 Vulkan 雷达、红外、可见光及代理失联接管。不同工作负载的耗时应分别统计。

### 席位交接与计算监测

Qt 大厅右上角的“卡片 / 列表”同时切换共享场景、成员与席位、计算任务和本节点实例。首次打开默认使用卡片，之后沿用本机上次选择。两个视图共用数据与选中项，切换不创建新的会话、订阅或计算任务。卡片中的晴雨插图用于识别天气，数值来自当前采样或尚未启动的场景预设。任务右下角依次为累计发布次数、每秒发布次数。长名称或错误详情可悬停查看。

在浏览器选择“席位与计算”或“席位管理”。Qt 选中共享场景后显示相同的成员、平台、装备与任务，选择席位操作并执行。在线表示节点仍有该账号的有效会话，成员是持有该场景席位的账号。短时断网不释放席位。操作台断线时，其控制租约按原规则超时。

- 每位成员最多操纵一个平台。平台下的装备控制权随平台移交，数据订阅继续独立管理。申请新平台时仍可操作原平台，批准后原平台归主控，目标平台原操纵人转为观察席。
- 主控向在线成员发出交接邀请，对方确认后原主控转为观察席。新主控管理世界时钟和未分配平台，其他操纵席不变。计算槽配额仍归创建账号。没有邀请的成员不能自行提升权限。
- `POST /api/v1/runs/{run_id}/coordination` 要求 `expected_generation_id`、`expected_revision` 和 `action`。版本取自共享场景的 `roster.revision`。申请用 `request` 加 `platform_id`，撤回和释放用 `cancel`、`release`。主控使用 `approve`、`deny`、`recall`、`offer` 加目标 `account`。接任用 `accept`，取消邀请或谢绝用 `withdraw`。有在途控制命令时请等命令完成后再交接。版本冲突返回 409，应刷新确认后重新提交。
- 世界进程故障后，浏览器可在详情中恢复检查点，Qt 通过任务管理恢复。恢复保留成员和平台授权，切换代次并清理旧租约与未决申请。启用持久存储时，服务重启后按同一账号目录和节点身份重新接纳有检查点的实例，已停止实例保持离线。
- 主控的计算摘要显示时钟、平台运动、装备进程和设备发布量，最多展示 16 条，完整清单在任务管理。每秒发布按墙钟采样窗口统计。GPU 指标来自整机采样和计算代理心跳，同一物理显卡上的各代理读数不能相加。海岸雷达预览走 CPU，设备未订阅时不会产生测量结果。没有测量值时显示横线。
- 运行上面的验收命令时额外设置 `LOBBY_CLUSTER=1`，即可为晴天世界启动两个隔离计算代理，验证双雷达分配。单独的三路 Vulkan 验收见下文 P1 章节。

## 个人工作空间与实时任务管理

浏览器入口为 `/` 或 `/workspace`，场景设计仍可从 `/design` 直接进入。Qt 启动器点击“统一仿真大厅”，或使用下列命令。登录时使用已有个人访问令牌，Qt 也支持从启动环境读取 `VSGRAYSIM_ACCESS_TOKEN`。令牌不写入跳转网址。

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

每台计算机运行同一版服务、引擎、场景资源和前端构建。默认每个账号分配到一台服务节点。要让同一账号访问多台节点，在网关配置中显式设置 `shared_accounts` 为 true，授权节点使用同名账号和相同的令牌摘要。两个服务的 `VSGRAYSIM_NODE_ID` 分别设为 `air` 和 `sea`，与网关名称和目录中的 `host_node` 一致。每个场景只配置一个宿主。登录时通过 `X-World-Node` 指定目标节点，登录结果中的 `lobby_nodes` 仅列出该账号获准访问的节点。每台服务只持有本节点的账号摘要。网关只需各节点的摘要文件，令牌由客户端持有。节点服务绑定回环地址，远程连接通过受控隧道转到网关所在机器的不同本地端口。每个客户端也可通过隧道将网关映射到自己的本机端口。网关使用 Python 3 和 aiohttp。

```json
{
  "shared_accounts": true,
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

## 凯库拉六人协同

需要直接运行样板时，给现有仿真服务指定 `--catalog config/service/kaikoura-six-projects.json`，节点名使用默认的 `local` 或 `air`。使用已配置的账号进行多人登录。该专用目录不改变默认大厅中的晴天和中雨场景。

需要编辑或另行发布时，在凯库拉空白草稿的智能部署框输入 **凯库拉六人协同**，预览后应用并保存，发布草稿并在大厅命名上线。首位用户启动共享世界，其余五个独立账号在同一张场景卡中加入。所有用户共享同一代次、仿真时钟和环境。场景模板位于 `config/deployment/kaikoura-six.json`，使用 `models/Terrain/Regions/kaikoura/semantic/detail.vscene.json`。

| 建议席位 | 工作内容 |
|---|---|
| 主控 | 查看全局、分配控制权、运行、暂停、单步 |
| 舰船驾驶 | CG-57 车钟、舵令 |
| 雷达 | 舰载脉冲雷达、查看回波 |
| 光电与测深 | TV、中波红外、舰底单波束测深 |
| 直升机驾驶 | AH-64 前飞速度、升降率、偏航角速度 |
| 车辆驾驶 | G63 车速和前轮转角 |

X8 沿示例航线自动飞行，人员模型是岸上静态目标。用户名称可自行设置，模板不绑定账号。驾驶员在席位管理中申请平台，主控批准后单独指定各装备操作员。未单独分配的装备由平台驾驶员操作。主控可收回装备，操作员也能主动交还。交接立即撤销原控制租约，其他用户仍能订阅数据。

海岸相机使用 CPU 表面视线预览，分辨率 96 × 64，每 0.4 秒采样，光照与热响应为估算。测深按换能器位置检查浸水和垂直地形回波。裸地模型未覆盖的海底会报告无回波。示例不提供实测海底地形、搜索声呐或标定热像。直升机使用辅助速度模型，汽车使用运动学自行车模型。协同配置对直升机和汽车使用四纹素图集块，保留基础模型的体素尺寸。

在仓库根目录执行 `python3 tests/kaikoura_six.py build/no-vsg-product/service/vsgraysim_sim_service`。设置 `SIX_UI=1` 并提供 Playwright 和 `CHROME_BIN` 可同时打开六个隔离的浏览器会话。默认验证设计器发布流程。设置 `SIX_PRESET=1` 切换为专用大厅，设置 `SIX_FRAME=/tmp/kaikoura-six.jpg` 可检查暂停时的原生三维视口。测试使用临时账号、独立端口和临时服务目录，结束后清理。

### 平台与装备之间的交互设计

凯库拉的例子中，舰桥负责船的运动，雷达、相机和测深仪共用这条船的位姿。装备显控只申请所选装备的数据租约，不申请世界视口。浏览器在取得席位身份后再决定是否启动三维。装备席默认选中已分配的首台设备，雷达、相机、测深仪之间可以切换。平台驾驶席保留三维和操作仪表，主控可查看全局三维。Qt 独立装备子窗口沿用原来的单面板。操作权、只读数据订阅和三维视口分别管理。一个人在另一台电脑上接替操作时，其他观察者的订阅继续有效。

| 方向 | 已接入的接口 | 交互约束 |
| --- | --- | --- |
| 平台向装备提供运动 | `platform_id`、`mount_id` 或 `mount_object`、`voxelEquipmentAperture` | 根据采样时刻的姿态和挂点变换获得孔径位置与朝向。明确安装偏移的坐标系，禁止重复施加平台旋转 |
| 装备席向后台发指令 | `equipment_control`、`set_acquisition`、设备支持的参数接口 | 同一装备只有一个写入者。独立分配时原平台操作者失去对应写权，仍可通过数据租约观测 |
| 装备向平台显控回报 | `equipment_data` 和 `/display/{generation}/{tick}/{equipment}` | 匹配世界、代次、内容版本与显示步。数据携带实际采样时间。测深无回波与水深零米分别处理 |
| 平台驾驶与主控 | `platform_control`、`run_control` | 驾驶席发送运动指令，主控负责推演。禁止客户端各自推进仿真时钟 |

后续可在仿真业务层增加按平台汇总的只读观测通道。舰桥一次订阅本船测深、设备在线状态和数据时龄。汇总仅引用已产生的产品，同一步的多个用户复用结果。数据超期、待机、设备故障或挂点丢失应显式标记，不能用旧数据冒充新数据。当前仍需逐台订阅。

若要从装备席联动平台，建议使用“请求、确认、执行、回报”的流程。以相机操作员请求改变观测方向为例，可转动挂架在自身限位内调整，超过限位时发送建议给驾驶席。驾驶席确认后，通过既有平台控制租约提交命令。回报应带操作号、生效步、执行状态和拒绝原因。交接、重连或恢复时重新校验代次与控制权。此类联动尚未启用。

### 席位交接与回收检查

使用安装有 Playwright 的 Node、Chrome、Python psutil 和 nvidia-smi。在同一服务上保留六个账号和四路数据租约，先打开雷达、光电两个纯仪器窗口。主控、舰桥、飞行和驾驶的三维窗口依次交接。每次先启动下一席，验证两席实际收到帧，再退出上一席，检查剩余席位继续显示。检查装备页是否误发视口或世界租约请求，并核对仪器快照步与实际采样时刻。关闭浏览器不应终止仍有订阅的仿真。最后释放装备租约后，检查测量进程退出。

```bash
SIX_PRESET=1 SIX_VISIBLE=1 SIX_VIEWS=build/viewport-delivery/handoff SIX_SECONDS=4 \
  python3 tests/kaikoura_six.py build/no-vsg-product/service/vsgraysim_sim_service
```

`views.json` 记录浏览器呈现和各席交接时刻，`samples.jsonl` 记录仿真周期、实际步间隔、测量端到端时延、各后台进程的 RSS/PSS/USS（MiB）以及整卡显存。进程内存汇总使用 PSS，浏览器本身不计入后台。场景和视口历史按不同生命周期释放，显存可能在最后一个使用者退出时才明显下降。设 `SIX_SHOTS=1` 可保留每席代表画面。仅在内存充足的机器上使用 `SIX_SIMULTANEOUS=1` 同开四个三维与两个装备窗口。

## 操作与限制

- POST /api/v1/sessions 使用 Authorization Bearer 取得临时连接号。后续请求使用 X-Client-Id。GET /api/v1/monitor 返回当前账号实例、计算任务和调度信息。服务器同时校验实例所有权、代次和控制租约。控制权限按命令短时持有，设备数据采用独立可续租订阅。
- 停止保存检查点并释放后台进程，恢复创建新代次并暂停。显式关闭实例会删除自动恢复记录。需要长期保留的实验请先手动归档，之后可创建独立的分支实例。
- 每节点通过 VSGRAYSIM_WORLD_WORKERS 限制并行世界数，VSGRAYSIM_WORLD_LOADS 限制同时加载数。多账号时 VSGRAYSIM_ACCOUNT_WORKERS 默认给其他账号留一个运行槽，最少允许一个。超额任务排队，调度器可先接纳其他账号。仅有一个运行槽时不能同时运行两个世界。
- 平台运动和场景时钟的发布量等于世界步数，装备量为实际发布帧数。发布率按墙钟增量计算。推进间隔 P95 包含等待，计算周期 P95 是发生推进的工作循环耗时。两项均不代表渲染帧率。画面帧、设备采样与状态刷新异步，分别带时间戳。
- 凯库拉目录显式开启 coastal_radar_preview。该模式的雷达通道接受 P0 脉冲雷达，每个脉冲采样九条射线，按照实时挂点与地形、体素和海面首交点形成相对幅度和相位，使用配置的采样率和噪声。浏览器显示首脉冲最多 512 点。该预览用于时序与链路联调，未标定 RCS、海杂波、云雨传播和多径。挂点、航线均为示例设定，CG-57 使用 RadarRig/hull.obj 船体。原 GPU 陆地测量链路的介质限制保留。
- 场景编制对象上限为 320，独立碎块上限仍为 256。静态建筑贴图、其余模型贴图、地形影像各自限制为 128 MiB。静态建筑与其余对象各限 800 万表面顶点，全场共享 1600 万体素上限。实时几何单组件上限 256 MiB，完整版本和恢复检查点上限 512 MiB。已发布的部署快照校验模型和部署目录摘要，使用旧目录的快照可能需要复核并重新发布。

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

正式服务按实例创建装备分组。配置 `VSGRAYSIM_MEASUREMENT_WORKERS` 可以调整每个世界的分组上限，取值 1 至 4。本机 Vulkan 装备默认每个可用独显一组，最多四组，受装备数量和节点预算限制。本机海岸 CPU 预览默认 1 组，雷达、可见光和红外共用一个按需读取的几何缓存。接入集群时默认 2 组。配置 1 时所有装备在一个子进程中按各自的时钟工作。直接嵌入引擎的原有调用仍可使用进程内模式。

- `task_runtime/MeasurementPlan.h` 只处理装备编号、类型、负荷和分组数。根据每秒像素或快时间样本数量估算负荷，优先放置大任务。估计值不代表实际 GPU 用时。分配顺序与设备在配置文件中的排列无关，每台设备仅分配一次。一个代次中分组固定，保持曝光历史和跨步脉冲状态。
- `VoxelEquipmentProcess` 为各组维护独立子进程、收发线程和有界队列。世界进程按有效计算需求启动分组，在每步发布后一次性冻结姿态和几何引用。各组只读同一版世界数据，独立保留历史并按采样时刻插值。海岸预览每步计算脉冲，陆地 GPU 允许合并未到期的步。单个分组无法继续接收时，所属实例等待，保持时间顺序。没有有效需求的分组空闲约 5 秒后可回收。
- 任务携带实例代次、分组号、子进程启动序号、请求序号、操作、世界步、状态版本和几何版本。子进程校验任务和所属装备，回传任务标识及原有二进制产品。世界进程复核平台、设备、采样时刻、帧号和几何版本，并按当前计算需求发布。暂停、单步、检查点和几何换版等待所有组处理完此前任务。装备进程故障会撤销该分组未确认的结果，独立重试。世界进程本身故障时仍需从实例检查点恢复。
- 本机节点账本在启动前限制分组数，进程启动时再申请实际配额。海岸读者按 1 个 CPU 槽和 2048 MiB 内存估算。本机多装备预览在至少四个 CPU 槽的节点上尝试预留第二个槽并行处理相机扫描行，额度不足时自动回退到单槽。陆地 GPU 进程按 1 个 CPU 槽、512 MiB 内存和 512 MiB 显存估算。配额是准入估值，不是操作系统硬上限。各进程分别解码几何，可能占用多份 RAM 和显存。并发启动竞争导致最终配额不足时，实例会报告错误。
- Qt 和网页使用同一套监控快照格式。装备行显示分组和 PID，进程行显示完成步、队列、RSS 和往返 P95。`measurement_pipeline.truth_ticks` 是各进程处理步数之和，世界步数看 `clock.tick`。跨进程取同步边界使用所有已分配进程的最小完成步。RSS 含共享页面，其总和不能等同于系统独占内存。
- 默认使用本机子进程。配置 `VSGRAYSIM_MEASUREMENT_HUB` 后，`distributed_workers` 表示服务启用分布式装备通道，在线状态与容量看 `scheduler.cluster`。按账号路由世界和在世界内调度装备可以独立启用。

## P1 同一实例跨节点计算

世界进程是唯一时钟和真值所有者。它负责平台运动、碰撞、快照发布、需求和结果提交。装备分组通过本机专用 Unix 套接字提交给 `tools/measurement_cluster/hub.py`。每台计算机上的 `agent.py` 主动注册，每个槽发起一次阻塞领取。调度器按队列顺序选择与计算后端和可用内存匹配的任务。一个槽独占一条有序连接和一个原生 `--measurement-worker` 进程，保持连续曝光、脉冲和姿态历史。多槽可以位于同一台机器。需要三个设备分开时将世界分组数设为 3，并在三台机器各提供一个槽。

### 只读资源的生命周期

世界进程持有可编辑的占用、碰撞、破坏和运动状态。受管海岸预览与陆地任务共用增量几何发布格式。发布时按对象引用不可变的体素、地形和表面组件，只有变更过的组件使用新编号。保存和恢复仍使用完整检查点。

海岸雷达进程按每个脉冲的九条原始射线选择可能相交的静态地形和建筑。包围盒覆盖体素网格与实际表面顶点。命中候选使用原来的网格、三角形求交和姿态插值，最近访问的 16 个对象按几何版本缓存。保留旧版本的脉冲通过硬链接固定当时的数据。运动平台、海洋和动态状态独立保留。未提供范围的旧文件走完整读取。

同机代理可在启动参数中加 `--local-hub-socket` 并指定当前协调器的 Unix 套接字。协调器与代理应属于同一可信系统用户，套接字位于私有目录。只有套接字设备号与 inode 相符、目录可硬链接时才就地引用只读组件，接收方仍校验文件长度与 SHA-256。跨机器和跨文件系统走原有的校验传输。工作目录应允许为历史样本保存硬链接。

本机同一世界中分配到同一组的 Vulkan 装备共用一个测量进程和场景资源，设备各自保留采样时序、控制通道与产品。多席位共用现有三维渲染进程，各席保留相机、时域历史和编码输出。渲染与测量仍各自持有 Vulkan 上下文。显式拆分的 GPU 组会各自持有测量资源。

### Vulkan 任务图和多卡部署

运行以下命令确认设备。清单返回当前测量可用的 Vulkan UUID、局部显存、预算余量、队列数和雷达所需的共享浮点原子加能力。无配置时优先选独显，存在独显时不会自动加入软件设备。服务、协调器和代理应同时更新。

```bash
svc=build/no-vsg-product/service/vsgraysim_sim_service
"$svc" --gpu-devices
```

| 进程环境变量 | 用法 |
|---|---|
| `VSGRAYSIM_SENSOR_GPUS` | 逗号分隔的本机 Vulkan UUID，或兼容 Vulkan 设备列表的零基序号。跨重启建议用 UUID。 |
| `VSGRAYSIM_SENSOR_GPU` | 固定单个测量设备，优先于列表。工作进程启动时由调度器写入。 |
| `VSGRAYSIM_RENDER_GPU` | 固定主视口设备，需要能呈现到该窗口。 |
| `VSGRAYSIM_ENVIRONMENT_GPU` | 固定独立的局部体素云求解器。视口内的天空、大气合成仍用视口设备。 |
| `VSGRAYSIM_GPU_QUEUES` | 每个逻辑设备的通用队列数上限，默认 4，取值 1 至 8。设为 1 可对照单队列。 |
| `VSGRAYSIM_MEASUREMENT_WORKERS` | 按世界指定 1 至 4 个装备分组，分组数可以超过设备数，会增加场景副本。 |

`lib/voxel_vulkan/tasks` 随 GPU 后端独立构建。调用方声明任务、资源编号和半开区间、读写方向、优先级以及可选的显式依赖。图编译器按声明顺序推断读写冲突，拒绝环路。每个执行器持有命令池和每条通用队列的时间线，提交后可用 `wait(0)` 查询，完成前不能复用同一执行器。图外生产者和消费者使用通用队列 0，独立图可以持有各自的执行器。图内的布局转换和任务内部屏障由录制函数负责。无时间线或单队列时合并录制，以围栏收尾。

原生接收器只合并完全相同的场景变换和可见性。任务图先更新一次顶层加速结构，再按独立装备或整行条带派发主射线。条带边界对齐 8 行，最后一段保留尾行，用全图坐标写回同一设备上的 G-buffer。光学、直方图和雷达归约等全图步骤等全部条带完成后才运行，末端合并读回。单幅硬件光追相机默认整幅提交。其余图按每 262144 像素一条、每台装备可用队列数为上限自动分配。多采样曝光、逐脉冲运动和绑定动态云场的测量保留时序。队列峰值表示实际提交使用过的队列数量，不保证硬件同时执行。

跨设备以装备分组为单位，各组从同一世界版本建立本地场景副本。受限装备优先选择兼容设备，按预算余量与预计负荷分配，重启时轮换候选设备。远程代理启动时探测本机设备，默认每张可用卡一个槽。代理按活动租约、可用的利用率和显存余量分配新工作，协调器会过滤不支持雷达原子操作的代理。故障迁移沿用代次校验、重放和重新发布。运行中的曝光、单个 CPI、主视口和一张图的条带均不跨卡拆分。没有跨机器传递 Vulkan 句柄。

监控的装备行提供 `device_uuid`、`active_queues_peak`、`graph_tasks`、`trace_strips`、`shared_refits`、`queue_submissions`。这些为所属工作进程内任务图的统计，同一分组的多行不能重复相加。单独的脉冲、云场和串行参考路径不计入图内提交数。

### 资源验收

联调脚本使用真实 Qt 窗口、Chrome、两个本机隔离代理和凯库拉样板。运行阶段取 10 秒，两端按不同仿真步去重。后台按 Linux smaps_rollup 的 PSS 计数，含仿真服务、世界、装备、渲染和编码，不含 Qt、Chrome 和 Python 代理。显存取整卡读数。单独的 Vulkan 分组测试使用凯库拉陆地分区，按测量进程 PID 读取显存。两类数据分开比较。

```bash
b=build/no-vsg-product
svc=$b/service/vsgraysim_sim_service
QT_QPA_PLATFORM=offscreen DIRECTOR_PROFILE=1 DIRECTOR_UI=1 DIRECTOR_NODES=1 python3 tests/kaikoura_director.py "$svc" "$b/p21/ui"
VSGRAYSIM_MEASUREMENT_WORKERS=2 python3 tests/kaikoura_gpu_residency.py "$svc" "$b/p21/split"
env -u VSGRAYSIM_MEASUREMENT_WORKERS python3 tests/kaikoura_gpu_residency.py "$svc" "$b/p21/batched"
ctest --test-dir "$b" -R '^world_runtime_kaikoura$' --output-on-failure
```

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
- 心跳间隔 1 秒，超时 4 秒，连接断开立即撤销。没有可用槽时单次排队上限 10 秒。首次远程启动总等待上限约 240 秒，普通计算响应等待 30 秒。控制连接和计算连接分开，取消时关闭旧通道。备用进程可用后，在同一代次内优先逐步补算，历史不足时从当前快照恢复并累计 `skipped_steps`。没有备用槽或反复失败时需要运维介入。协调器是单点，世界进程仍通过已有检查点恢复。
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

世界每步按运动、环境响应、物理、发布顺序执行。零工作项阶段也标记完成。世界所有者检查发布步号，测量进程只消费已发布的只读快照。装备按真实时间窗生成数据，暂停和检查点等待可用分组排空。监控中 `depends_on` 为固定的阶段依赖，`completed_tick` 为进度，`task_revision` 表示本代次内的策略变更序号。等待备用进程时其他分组可继续，开始补算后短时限制世界推进，直至追上当前步。仅适用于当前观测型测量，不能把该降级策略直接用于必须反馈给动力学的控制任务。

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

## 服务恢复与多速率时序

大厅、实例详情和任务监控共用 `lifecycle`。世界按 `queued → loading → paused` 接入；控制后可进入 `waiting_for_leases` 或 `running`。停止保留检查点，关闭清理实例。故障和停止后可由主控恢复，若同场景已有活动世界则拒绝。恢复会更新代次，保持同一实例编号和席位，原会话及命令租约不继承。恢复后先暂停，需要重新申请租约和运行。

- 账号服务、固定端口服务默认启用。匿名临时端口为一次性预览，设置 `VSGRAYSIM_STATE_DIR` 可显式启用并指定父目录。默认目录为 Qt 应用本地数据目录的 `live-v1`。场景目录文件路径、节点名和账号文件路径共同划分存储空间，同一空间只允许一个服务持锁。改变这些路径或节点名后不会自动迁移。
- 初始化、单步、暂停、手动检查点和停止均保存。运行时每 1500 个世界步保存一次，按 20 ms 步长约为 30 个仿真秒。环境变量 `VSGRAYSIM_CHECKPOINT_STEPS` 可调整周期，0 禁用周期保存。保存需要排空可用装备队列、写世界和云场，可能拉长当次墙钟周期。正常关服会尝试保存尚未提交的进度。强制中断只能回到最近一次已提交的检查点，首次提交之前没有可恢复世界。
- 世界进程先生成一组独立文件，服务再原子替换实例清单。云场保存水汽等热力数据、风速场、压力场、风程与不足一步的余时，恢复时检查尺寸、步号及摘要。启动要求同一工程发布版本和有效账号。装备策略、接收机参数和完成的产品计数随检查点保存。上代进度可查 `resumed_equipment`。不复用旧显控帧、单次采集或半个积分窗。
- `time_alignment` 报告世界时间、云场发布步、每个装备组完成步和滞后。云场按 50 ms 子周期累计，装备按各自的曝光或脉冲积累周期调度。不同组的最近产品可以属于不同采样时刻，不能把旧帧标成当前步。空闲组的完成步不等于当前世界进度。
- 同一世界进程内，异步装备组最多保留 256 份连续姿态和几何引用。几何、有效需求或接收机设置改变时不跨界重放。符合条件时从已确认步前预热采样窗口，跳过已提交产品，逐步提交缺口。提前暂停时等待已启动的补算排空。监控任务展示 `replayed_steps` 和 `skipped_steps`。该短期历史不跨世界进程重启，也不能替代需要物理反馈的同步计算。

```bash
python3 tests/kaikoura_restart.py build/no-vsg-product/service/vsgraysim_sim_service
VSIM_CLUSTER_LIVE_LOSS=1 VSIM_CLUSTER_LANES=3 python3 tests/kaikoura_cluster.py build/no-vsg-product/service/vsgraysim_sim_service /tmp/kaikoura-replay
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

### 单张图像的任务拆分验证

用下面的命令在项目根目录复测。基准只在内存中读取凯库拉陆地样区，移除该副本的海洋，固定场景变换、外参、60° 水平视场和晴空光照。选择可见光相机的线性场景辐射输出，避开每帧探测器随机噪声。相机、资产、加速结构、着色器和读回精度在各组间共用。

```bash
b=build/no-vsg-product
cmake --build "$b" --target sim_gpu_task_bench sim_native_gpu_tasks
ctest --test-dir "$b" -R 'native_gpu_(single_queue|task_graph)' --output-on-failure
"$b/tests/sim_gpu_task_bench" 3840 2160 120 "$b/owned.json"
"$b/tests/sim_gpu_task_bench" 3840 2160 120 "$b/recycled.json" return
```

同一进程轮换整幅、单队列四条带、双队列双条带、四队列四条带。设备队列不足时跳过不可用策略。预热每组 6 次，逐帧按位比较 RGBA32F 与整幅参考，检查尺寸、测量数和实际队列数，失败返回非零。对比发生在计时区间外。每组保留原始采样与最近秩 P50、P95、P99，时间单位为毫秒。

- `gpu_work` 包括加速结构更新、主射线与合流、全幅光谱着色。`gpu_total` 还包括到主机可见暂存区的 GPU 复制。五个时间戳都写在第零队列，跨队列只计关键路径，不累加各队列工作时间。
- `delivery` 为同步调用 `advanceTo` 到图像交付并返回的墙钟时间，包含主机排队、等待、复制和时间戳读取。不包括场景首次加载、后续编码、网络、显示或完整仿真。
- 默认调用方取走每张图像，不归还存储。`return` 以 `pixels.swap(product.rgba)` 将用完的上一帧归还。同步消费且不移走图像的回调会自动复用。单接收器最多保留一个 128 MiB 的 RGBA 缓冲。回调方持有的结果不会被覆盖。读回过程仍含一次暂存区到自有结果的复制。
- 用 `GpuSensorRuntime::setTaskPolicy({4,1,true})` 指定单队列四条带并采样，`{4,4,true}` 可对照多队列。用 `lastTaskSample()` 取最近一次调度的单接收器计时，`setTaskPolicy({})` 恢复默认。默认不开时间戳。仅在支持 GPU 时间戳的设备上启用采样。
- 调优时先对比同一输出策略下的 `trace_join` 和 `gpu_work`，再查 `gpu_copy`、`host_copy` 及交付分位数。显卡频率、PCIe 链路状态、主机缺页和其他进程都会影响连续运行结果。多队列无法代替多卡实测。
