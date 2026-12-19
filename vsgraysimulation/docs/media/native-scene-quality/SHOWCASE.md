# 对外演示素材总览

这组素材用于介绍自研体素地球、天气、云、海洋、日月大气和 Qt/B/S 共用后台链路。
所有视频和截图均来自地球测试程序的 Vulkan 实际输出；它们是仿真画面，不是实拍视频，
对外介绍时应保留这一说明。

## 推荐的对外演示顺序

建议将素材剪成约 90 秒的短片，按以下顺序组织：

1. **地面到云顶**：播放[日间穿云原片](cabin-climb/day.mp4)，展示地面起步、进入厚云、穿出云顶和云海俯视。
2. **昼夜对照**：接[日夜同步视频](cabin-climb/climb-comparison.mp4)，说明同一航线、同一场景和不同太阳/月亮状态。
3. **天气与海岸**：播放[海岸天气对比](coast-and-weather/scene-comparison.mp4)，展示地形、海面、云层和天气变化的统一合成。
4. **云边质量**：播放[近云边航线](cloud-edge-latency/scene-comparison.mp4)或[侧向穿云片段](cloud-side-flight/side-flight.mp4)，重点展示薄云边、云内明暗和风场重投影。
5. **日月与夜间地形**：播放[太阳/月亮对照](taipei-sun-moon/taipei-sun-and-moon.mp4)和[月光山坡](taipei-moonlit-slopes/taipei-moonlit-slopes.mp4)。

## 素材分类

| 主题 | 推荐视频/主图 | 可说明的能力 |
| --- | --- | --- |
| 穿云飞行 | [day.mp4](cabin-climb/day.mp4)、[night.mp4](cabin-climb/night.mp4) | 体素云、风场、云底/云顶、昼夜曝光 |
| 昼夜对照 | [climb-comparison.mp4](cabin-climb/climb-comparison.mp4) | 同航线日夜对照、天空和地面月光 |
| 海岸天气 | [scene-comparison.mp4](coast-and-weather/scene-comparison.mp4) | 地形、海洋、云和天气统一渲染 |
| 云边与时域 | [scene-comparison.mp4](cloud-edge-latency/scene-comparison.mp4)、[side-flight.mp4](cloud-side-flight/side-flight.mp4) | 薄云边、重投影、GPU 时延对比 |
| 海况 | [环境观测索引](taipei-environment-observation/index.md) | B0–B8 风况、海面高光、不同视角 |
| 日月与大气 | [celestial-appearance](celestial-appearance/index.md) | 太阳/月亮盘面、光晕、冰晶晕、季节差异 |
| 四季和天气 | [seasons.md](celestial-season-weather/seasons.md)、[weather.md](celestial-season-weather/weather.md) | 四季太阳/月亮位置、晴天/霾/阴/雨/雪 |

## 适合 PPT 的静态页

- [穿云日夜六阶段](cabin-climb/overview.jpg)
- [海岸地形与天气](coast-and-weather/terrain.png)
- [云边与天气对照](cloud-edge-latency/cloud-native-crops.png)
- [太阳与冰晶晕](celestial-appearance/sun-ice-1080p.png)
- [月亮与冰晶晕](celestial-appearance/moon-ice-1080p.png)
- [台北环境观测总图](taipei-environment-observation/ridges.jpg)

## 对外介绍时可强调的技术点

- 自研 Vulkan 体素场景核心，支持地形、目标、云和局部场景增量更新。
- 云场由后台仿真发布，Qt 和 B/S 视口按同一仿真 tick 读取同一版本的密度与光学数据。
- 云渲染包含密度积分、云内光照、薄边逐像素积分、风场位移和时域重投影。
- 海洋包含连续波谱、天气风况、日月反射、海雾和近水面扰动。
- 太阳、月亮、大气、星空和地面照明使用统一时间系统和 HDR 光照链路。
- 所有视频和截图均可关联到对应的机位、UTC、曝光、GPU 帧耗时及回归记录。

## 性能与真实性说明

素材中的性能数字应与对应目录的 `timings.json` 或 `index.md` 一起引用，不要只截取单帧
耗时。当前台北阴雨航线在 RTX 4060 Laptop、1920×1080 下的最新稳定统计为 GPU P95
约 40.8 ms、含读回 P95 约 48.9 ms；这意味着当前版本仍在继续优化，不能对外宣称已经
达到 33.3 ms P95、UE 或 DCS 的完全等效画质。

台北地形使用 GLO-30 DSM 与 Sentinel-2B 影像。影像和 DSM 的实际分辨率、建筑/道路的
推定部分及天气设定，详见各专题目录的说明。对外材料应把“仿真结果”“实测数据”和“推定
建模”分别标注，避免把视觉演示描述成真实测量结果。

## 校验与复现

- 穿云日夜素材：在[cabin-climb/index.md](cabin-climb/index.md)执行 SHA-256 校验。
- 日月、大气和天气素材：参见[celestial-appearance/index.md](celestial-appearance/index.md)
  与[celestial-season-weather](celestial-season-weather/seasons.md)。
- 海况与地球环境素材：参见[taipei-environment-observation/index.md](taipei-environment-observation/index.md)。
- 所有素材均保留原始分辨率和原始色调映射输出；裁切图仅用于 PPT 版式，不作为新的渲染结果。
