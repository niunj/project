# 前端统一环境控制接口

此模块提供场景时间、天气、云参数和海况的命令、校验与状态回报。
不拥有窗口、GPU 资源或时钟，不重写天空/云/海洋/多波段算法。
公共接口是 `include/vsgraysim/environment/EnvironmentControl.h`，依赖标准 C++17、
nlohmann JSON 和现有纯数据算法 `earth::SceneWeather`。

## 已接入与边界

- Qt `SceneAuthoringPanel::environment()` 已改用统一 Controller 提交原子事务。
- `VoxelEnvironmentHost.h` 是现有 `VoxelScene` 的引擎适配器，调用原有 `world.edit()`；
  不创建绘制节点，不改碰撞分辨率，不维护另一套状态。
- 浏览器适配器 `web/sim-console/src/environment-control.ts` 提供同协议的请求构造、
  回报校验和可注入传输。**尚未增加 HTTP 路由或浏览器控件**。
  服务集成方需接到已鉴权的现有场景实例，在场景 owner 线程调度 Controller。
  不应在 HTTP 线程直接访问 `VoxelScene`，也不能绕过会话、租约或项目访问检查。
- 场景文件继续使用已有 `utc_origin`、`weather`、`ocean` 字段，
  不改变 `.vscene.json` / `.vsimscene` 的已有发布链路。

## 模块职责

| 接口 | 职责 |
|---|---|
| `Snapshot` | 当前场景实例、版本、tick、固定步长、暂停状态和已创作的环境参数 |
| `Host::read` | 从场景权威状态读取；不是前端缓存 |
| `Host::commit` | 校验版本/tick/暂停状态，在同一 owner 线程原子提交整个事务 |
| `prepare` | 校验前端参数并生成既有 `environment` / `ocean` 命令 |
| `describe` | 用现有 `sceneUtc`、天气采样和地表积累算法生成状态回报 |
| `Controller::handle` | 协议版本、场景隔离、版本冲突、重试和错误处理 |
| `EnvironmentDocument.h` | 离线编辑适配：保留整份场景文档的其他字段，不负责文件写入和项目版本 |

`VoxelEnvironmentHost.h` 属于引擎接入层，不应成为浏览器或公共协议的类型依赖。
产品已链接包含 `SceneWeather.cpp` 的领域库；集成时不要再编译一份相同实现。
独立测试才直接编译该文件。根 CMake 和服务调度核心未在本轮修改。

## 命令示例

```json
{
  "schema": "vsgraysim.environment.command",
  "version": 1,
  "operation": "apply",
  "scene_id": "kaikoura",
  "instance_id": "server-issued-scene-instance-id",
  "request_id": "client-generated-uuid",
  "expected_revision": "42",
  "patch": {
    "utc_origin": {"year": 2026, "month": 12, "day": 17, "hours_utc": 5.5, "time_scale": 1},
    "weather": {"enabled": true, "initial": {"preset": "light_rain"}},
    "sea_state": {"beaufort_force": 4, "wind_azimuth_deg": 95}
  }
}
```

读取使用 `operation: "read"`，不带 `patch` 或 `expected_revision`。
场景和实例 ID 必须由所属服务/宿主提供；示例名称不能作为全系统固定实例 ID。
Qt 本地面板是一次性 owner-thread 调用，不会把其本地标识用于跨用户服务。
版本与 tick 在协议中使用十进制字符串，避免 JavaScript 丢失大于 2^53 的整数精度。

## 参数与语义

- `utc_origin` 是**仿真零时刻**的 UTC，可部分修改；支持 1900–2200 年及真实日历校验。
  `time_scale` 是昼夜倍率（0–3600），不改变固定动力学步长、帧率或天气的仿真秒时间轴。
- `weather` 替换完整天气配置，直接使用现有 SceneWeather 格式。
  `initial` 与 `transitions` 支持晴、阴、雨雪预设，以及云量、云底/顶、光学厚度、
  能见度、风、温湿度、降水和地表积累参数。云风格没有新增第二种算法。
- `sea_state` 使用现有蒲福 0–8 级的创作预设，不称为实测海况。
  同时更新海洋风场和天气 initial 的风向/风速；保留既有天气 transitions，不重写未来关键帧。
- `ocean` 可细调风、风浪/涌浪尺度、水温、海雾，保留水域范围、参考面、物理网格和其他数据。
  直接 `ocean` 调整是独立海况参数；需要初始风联动时使用 `sea_state`。
  波谱参数变化按现有规则清除派生 harmonics，由原有加载器重新生成。
- 不允许通过本接口修改 `cell_size_m`、地形、碰撞精度、占用或模型。
- 本版使用现有 UTC 星历；不接受未接入的手工太阳/月亮方向。支持项可从 `capabilities()` 读取。

所有单位沿用现有场景格式：米、米/秒、方位角（度，北为 0，顺时针）、开尔文、
雨量 mm/h；雪量 `snow_water_mm_h` 是水当量，不是积雪厚度。

## 时间、冲突、重试

目前 `VoxelScene::edit` 要求暂停，因此本接口的生效边界是“暂停状态下的当前 tick”。
运行中返回 `pause_required`；不会暗中暂停、推演或插入未实现的未来环境事件。
单步/运行/暂停仍由原有仿真控制链路负责。本模块只读取它提供的 tick 和固定步长。

同实例中保留最近 64 个成功命令的回报；同 request ID、同请求内容重试返回原回报，
不会二次提交。改内容复用 ID 返回 `request_id_conflict`。
缓存不是持久日志：服务重启或缓存淘汰后依赖 expected_revision 防止重复修改。
重开场景必须分配新的 instance ID；浏览器重连先读权威状态。
重放回报描述的是原命令的生效版本，不应覆盖更新的本地状态；需要时随后发起 read。

宿主如果在提交后抛异常，回报为 `indeterminate / commit_outcome_unknown`，
要求重新查询，不虚构“已回滚”。项目保存、撤销、多人编辑权限和持久历史继续由现有宿主处理。

## 接入形式

```cpp
// 在权威场景 owner 线程创建并持有，寿命不超过 world。
environment::Controller controller(
    environment::voxelEnvironmentHost(world, sceneId, instanceId));
auto response = controller.handle(requestJson);
```

服务端可直接返回 `response`，但需先完成现有身份校验、租约检查和 owner 队列调度。
本模块最多接收 64 KiB 的已解析命令；传输层仍需在解析前设置请求体大小限制。
浏览器调用 `sendEnvironment(existingAuthenticatedTransport, request)`，
传输不确定时保留相同请求与 ID，不自动重发新命令。

## 独立验证

```bash
cmake -S lib/environment_control -B build/environment-control-contracts -DCMAKE_BUILD_TYPE=Release
cmake --build build/environment-control-contracts -j 2
ctest --test-dir build/environment-control-contracts --output-on-failure
build/environment-control-contracts/environment_control_tests \
  models/Terrain/Regions/kaikoura/semantic/detail.vscene.json \
  build/environment-control-contracts/wire-fixture.json
node tests/environment_browser_contracts.cjs build/environment-control-contracts/wire-fixture.json
```

测试复用实际凯库拉场景文档，验证其他对象/地形数据保持一致，环境参数保存重开一致，
并使用 C++ 回报测试 TypeScript 适配器。宿主采用事务测试适配器，不代表完整产品已完成实际联调。
另有真实 VoxelScene 适配器头文件编译检查及 Qt 调用点语法检查。
本次不包含场景实拍、传感器图像对比或帧耗时测量。
