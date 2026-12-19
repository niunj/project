# 电波传播模型库

数值库 `vsgraysim::radio_propagation` 使用 C++17。模型目录提供固定标识、ITU-R 建议书版本、条款、适用范围、输入单位和输出单位。每次计算返回主量、诊断分量和状态。场景剖面、浏览器曲线、命令行和仿真服务使用同一计算实现。

| 模型标识 | 实现范围 | 主量 |
|---|---|---|
| `p525_free` | P.525-5 §2.3 自由空间各向同性点到点链路 | 基本损耗，dB |
| `p526_edge` | P.526-16 §4.1 单理想刀刃近似 | 附加衍射损耗，dB |
| `p840_liquid` | P.840-9 附件 1 §§1–2 小液态水滴 | 比衰减，dB/km |
| `p840_column` | P.840-9 附件 1 §3.1 输入已知液态水柱含量 | 斜程附加损耗，dB |
| `p838_rain` | P.838-3 雨强、路径仰角与极化角模型 | 比衰减，dB/km |
| `p676_gas` | P.676-13 附件 1 §1 逐谱线方法 | 总比衰减，dB/km，含干湿分量 |
| `p453_refractivity` | P.453-14 附件 1 §1 局部热力状态 | 折射度 N，含干湿分量及折射率 |
| `p834_effective_radius` | P.834-9 §2 恒定梯度近地路径 | 等效地球半径系数 k |
| `p835_reference_air` | P.835-7 附件 1 §1 全球参考大气，0–84.852 km 位势高度 | 温度 K，含总气压 hPa |
| `p528_air_ground` | P.528-5 附件 2 平滑地球空地预测，100 MHz–30 GHz | 单程基本传输损耗，dB |
| `p1812_terrestrial` | P.1812-8 附件 1 §§3–4、附件 1–2，室外剖面法，30 MHz–6 GHz | 单程基本传输损耗，dB |

## 接入

C++ 调用者链接 `vsgraysim::radio_propagation` 并引用 `<vsgraysim/radio/Propagation.h>`。`models()` 返回模型目录，`evaluate(model_id, inputs)` 计算一组物理量。数值库可从项目中的 `lib/radio_propagation` 单独配置和编译，构建不需要图形驱动、Qt 或 CUDA。

```cpp
auto result=vsgraysim::radio::evaluate("p838_rain",{
    {"frequency_ghz",24.},
    {"rain_rate_mm_h",30.},
    {"elevation_deg",0.},
    {"tilt_deg",45.}
});
```

原有仿真服务建立客户端会话后，可用 `GET /api/v1/radio/models` 查询目录，或用 `POST /api/v1/radio/evaluate` 提交 1–128 组数值查询。命令行 `voxel_scene radio-models` 和 `voxel_scene radio-evaluate REQUEST.json` 使用同一版本的产品协议，可用于离线回归和后台任务。

```json
{
  "format": "radio-model-request-v1",
  "queries": [
    {
      "model_id": "p676_gas",
      "inputs": {
        "frequency_ghz": 60,
        "temperature_k": 288.15,
        "dry_pressure_hpa": 1013.25,
        "vapour_pressure_hpa": 9.97288878634056
      }
    }
  ]
}
```

响应 `radio-model-response-v1` 按请求顺序返回。已注册模型有 `recommendation`、`section`、`primary` 和 `diagnostics`。缺参数、数值超界或超出几何适用范围使用状态码及空值。未知模型返回 `unknown_model`。包格式错误走命令退出状态或 HTTP 400。

`p1812_terrestrial` 查询在 `inputs` 同级提供 `profile`。每行依次是从发射端起的累计距离 km、地形平均海平面高程 m、代表性地表杂波高度 m、无线电气候分区代码。代码 1 为海面、3 为沿海陆地、4 为内陆。首点距离为零，后续严格递增。每个剖面允许 3–8193 点，请求总计最多 32768 点，CLI 和服务请求体最多 1 MiB。模型输入还包括终端地上高度、路径中心的 `DN`、`N0` 与纬度、时间和位置百分比，以及按接收高度修正的室外标准差。至海岸距离对陆地路径用 500 km 缺省值即可。目录接口列出参数键和单位。

## 台北场景与浏览器验证

```bash
cmake --build build --target voxel_scene
export VSGRAYSIM_TAIPEI_DATA_ROOT=/home/mte/EarthData/Taipei80km
python3 tools/radio_study.py --output build/radio-model-library/taipei-radio-model-library.html
ctest --test-dir build -R 'radio_model_library|radio_study_models' --output-on-failure
```

报告有链路剖面和模型库两页。剖面支持自由空间、单山脊、单项天气和直达天气合计。地形取自同一个场景快照。气体沿路径使用分层温压和水汽，全部路径覆盖才给出合计。云层使用非降水液态水密度，雨带使用雨强和极化角。三项有效时，合计路径损耗包含一次自由空间损耗与各天气分量。台北示例的天气数据为验证输入。

模型库页的曲线是后台在各扫参点重新计算的结果。每条曲线附固定参数算例和诊断量，浏览器可导出曲线 JSON。ITU-R 验证工作簿 8.3.0 提供气体 5 个频点的干湿分量、雨衰及云水柱算例。测试还覆盖等效半径适用区间、云柱仰角、地形缺采样、气体层缺口及层内分段积分。 [ITU-R 验证资料](https://www.itu.int/en/ITU-R/study-groups/rsg3/rwp3m/Pages/digprod.aspx)

当前产品是标量传播模型和大气参数。P.834 结果提供等效半径系数，P.835 结果提供参考温压。地形多径、相位、雷达 I/Q 和云雨体积散射属于后续可独立接入的模型。OTA 验收另需实测设备与天线数据。

## 正式仿真会话的台北传播校验

在仿真主控打开「台北 · 电波传播校核」。Qt 服务主控和 B/S 仿真主控都能提交模式选择。选择需要当前会话的运行控制租约，暂停时也能切换。现有 Qt「地球态势」和 B/S「显控」显示同一份发布结果。

| 校验模式 | 计算和图层 |
|---|---|
| 晴空自由空间基准 | 固定端点的 P.525 参考损耗，虚线标示参考路径 |
| 山脊单刀刃近似 | 同端点的单刀刃损耗，画出地形首次阻挡和主导样点标记 |
| 空地山坡 · 单刀刃近似 | 由高向低穿过台北山坡，区分入射段、地形首交和主导衍射障碍位置 |
| 同端点直达天气被挡 | 端点保持一致，阻挡时返回空损耗和空 I/Q |
| 通视高度云雨与气体 | 同一水平路径抬高端点，分别画出气体、云和雨带的穿越段 |
| P.528-5 空地平滑地球 | 2.4 GHz 空地链路。青色虚线是端点参考连线，数值含参考大气吸收和模型传播区判定 |
| P.1812-8 地面剖面 | 2.4 GHz 山脊两侧地面链路。显示几何遮挡与紫色模型地平线标记，统计损耗结合衍射、对流层散射与波导 |

合成 I/Q 以自由空间参考信号为单位幅度。额外功率损耗 `L` 对应样本幅度比例 `10^(-L/20)`。测试信号仅用于校对显示和传播数值。图层、损耗和样本与同一仿真 tick、状态版本、几何版本和本次选择版本一起发布。B/S 随原生 Vulkan 图像一起接收该帧的样本。三维视图使用 12° 全宽的归一化余弦幂示意主瓣。气体、液态云和雨带沿相同几何路径着色，液态云和雨带使用交错虚线，各段的 `loss_db` 来自同一次分层积分。

「台北近海 · 空地反射几何」是独立的台北新数据场景。青色实线表示入射，橙色虚线表示平面镜面反射，灰色虚线表示直达端点连线。镜面平面采用链路中点的平均海面高度。两段以同一接触点连接，且由场景地形检查通视。结果以 `geometry_reference` 发布，适用于检查几何和显示。实时波浪电磁散射、反射系数、相位和装备回波需使用进一步的传播模型。

后台记录地形剖面准备耗时、场景推进、状态发布与完整仿真周期。同一几何版本复用计算结果，几何准备中的重合剖面共享射线查询。相邻快照共享不可变的地形支撑锚点集合，实际修改时生成新集合，检查点仍使用原有的 `anchor_cells` 索引数组。这个专题使用独立的合成信号校验。

P.528 使用固定版本的 NTIA C++ 参考内核。P.1812 实现室外剖面预测与基本场强换算。官方校验覆盖 P.528 附带数据表抽取的频点、时百分比、高度与距离，以及 P.1812-8 官方包的全部损耗算例。P.1812 的建筑穿透损耗和全球数字地图部署属于扩展范围。室外求解器接收 `DN`、`N0` 数值，台北专题使用官方折射率网格在链路中心附近的插值。两条台北演示链路采用当地 EGM2008 大地水准面差的常数近似。地面专题从场景的体素地表采样，使用 DSM 作为地形代理，并设额外杂波高度为零，避免重复计入地表物体。30 m 采样间隔描述剖面取点频率。 [官方模型与验收资料](https://www.itu.int/en/ITU-R/study-groups/rsg3/rwp3m/Pages/digprod.aspx) · [NTIA 参考模型](https://github.com/NTIA/p528)

使用 P.528-5 英文组件 ZIP 和 P.1812-8 v8.0 验证 ZIP 可复跑官方比对。常规测试内置少量参考数据，无需联网。

```bash
python3 tests/radio_path_official_validation.py build/voxel_scene P528-components.zip P_1812_8.zip \
  --output build/radio-path-validation.json
```

ITU-R P 系列还包括 P.452 地面台站干扰、P.618 地空链路，以及 P.526 的其他地形和障碍算法。P.840、P.453、P.834 和 P.835 还有统计或数字地图部分。 [ITU-R P 系列总目录](https://www.itu.int/rec/r-rec-p)
