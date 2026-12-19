# 轨道地球与高空镜头参考

这份参考只用于画质校准，不作为运行时素材依赖。对照时保持相机视场、曝光、UTC 和太阳相位一致；不得把显示曝光增益拿去驱动物理或传感器辐射。

## 实拍基准

| 镜头 | 公开实拍 | 校准重点 |
| --- | --- | --- |
| 白天整球 | [NASA DSCOVR/EPIC 可见光整球](https://science.nasa.gov/svs/epic-view-of-earth/) | 同时检查暗海洋、陆地纹理、不同尺度的云系和大气散射。该照片的距离和太阳相位与本地机位不同。 |
| 轨道切向 | [NASA ISS013-E-54329](https://science.nasa.gov/earth/earth-observatory/the-top-of-the-atmosphere-7373/) | 侧视时沿高度向太空渐隐；参考照片用 400 mm 镜头裁切并增强了对比度。 |
| 近轨道、夜侧 | [NASA Earth at night / Black Marble](https://earthobservatory.nasa.gov/features/NightLights) | 夜侧地表应接近黑色；城市灯必须来自独立夜光数据，不能从白天影像推断 |
| 高空下降 | [NASA Earth Observatory atmospheric perspective](https://earthobservatory.nasa.gov/features/Atmosphere) | 地平线雾层随视线长度连续增加，离开高分辨率地形页不能出现硬切换 |
| 数字地球 | [Cesium 地表大气对比](https://cesium.com/blog/2018/10/24/ground-atmosphere-lighting/) | 分别观察盘面向边缘的衰减，以及太阳方向如何改变边缘颜色。 |
| 实时渲染 | [UE Sky Atmosphere](https://dev.epicgames.com/documentation/en-us/unreal-engine/sky-atmosphere-component-in-unreal-engine) | 参考接收点透射、空气远景和透明表面合成。引擎间采用定性比较。 |

## 当前实现的对应关系

- `native_voxel_atmosphere.glsl`：Rayleigh/Mie/Ozone 线性积分、窄大气边缘、星表与银河显示增益。
- `native_voxel_planet_cloud.glsl`：行星云壳的密度、短程自阴影、云顶暖边和轨道显示覆盖。
- `voxel_globe.frag`：旧 OrbitalGlobe 兼容路径的昼夜、月光、全球云覆盖和盘面边缘。
- `NativeEnvironment.cpp`：UTC 天文历元、季节性行星云/气溶胶微调；不会修改近地作者天气。

## 验收阈值

1. 大气边缘宽度在 350 km 轨道镜头中保持窄且连续，不能出现蓝色光环。
2. 原生行星云由路径消光决定覆盖率；用同一云壳计算背景与地表前方的散射亮度和遮挡。远轨道检查云系的轮廓，低轨道检查可分辨的次级云团。
3. 星点使用 HYG 子集的星等和 B−V 色彩，显示分支只做眼适应增益；反射、传感器和物理路径不使用该增益。
4. 当前仓库未包含 Black Marble 夜光栅格，因此夜侧不会伪造城市灯。接入夜光数据后应增加独立 `nightRadiance` 页和版本号，而不是复用白天 Sentinel-2 影像。

## 本地样片

最新样片写入忽略的构建目录：

- `build/orbital-season-weather/earth-disc-atmosphere-final.png`
- `build/orbital-season-weather/star-background-final.png`
- `build/orbital-season-weather/descent-overcast-1200km.png`

这些样片在当前机器上由 llvmpipe 生成，只用于视觉回归，不能据此宣称独显实时性能；独显验证必须记录 Vulkan 设备名、GPU P95/P99 和含读回耗时。

## 台北远距离机位

`tools/earth/capture_taipei_distant_views.py` 使用原生 Vulkan 地球测试程序、全球地图和台北实测覆盖，生成 30、60、120、400 km 四个机位。各机位均用 1920 × 1080、52° 垂直视场、2026-09-10 01:30 UTC 和相同曝光倍率。晴天复拍加 `--clear`，飞机和船的同位置长焦另加 `--telephoto`。输入快照可用 `--earth`、`--aircraft`、`--ship` 指定。全球瓦片准备见场景设计指南。该样板的行星云属于程序生成天气。

```bash
python3 tools/earth/capture_taipei_distant_views.py build/taipei-distant --samples 32
```

每个机位的 `command.json` 记录命令，`timing.json` 记录预热 5 帧后的 GPU 与含读回 P95/P99。样本数为 32 时，最近秩 P99 等于样本最大值。渲染检查使用显示页，台北有动态海面覆盖处按曲面海平面移除重叠的 DSM 平水面和瓦片裙边。当前以高差容差识别平水面，混合岸线三角形与海域外部渐变带予以保留。

海面广角与长焦在同一机位验证。采样覆盖完整区域影像时，使用主导波长与垂直地面像素覆盖的比例控制局部海面贡献；分辨不出波形时保留测绘水色。长焦可分辨波形时，由动态水面显示测区内部的海水。

## 台北昼夜和穿云连续镜头

使用同一地球测试入口录制两段 1920 × 1080、24 fps 的 H.264 视频。昼夜镜头固定在地球坐标系，以台北当地 06:00 为起点，每一帧推演五分钟，末帧是次日 06:00。下降镜头在白天沿一条连续路线穿过沿岸山脊上方的区域低云，经过实测地形并下降到海上船模旁。除相机和显示时间以外，船的仿真状态取自同一个海洋快照。

```bash
python3 tools/earth/capture_taipei_orbit_films.py day
python3 tools/earth/capture_taipei_orbit_films.py descent
```

视频位于 `docs/media/native-scene-quality/taipei-orbit`。每次录制的相机轨迹、逐帧 UTC 和 GPU 计时保存在 `build/taipei-cloud-cinema/movies`，也可用 `--frames` 指定独立目录。用 `capture_taipei_distant_views.py --samples` 复测固定机位时会同时启用 CPU 分段计时，并在报告中保留最慢五帧的 GPU、栅栏等待、主机读回与页上传数据。栅栏等待包含 GPU 执行，两者不可相加。视频编码和逐帧文件写入均在渲染含读回计时之外。

低云参考采用 NASA 空间站照片中的云顶尺度、受光方向和薄云边缘。参考图的地域和太阳高度与台北镜头不同，仅用于观察形态。固定机位的前后对照保留原曝光，分别放大山地云顶和海面小云。[南美西海岸低云](https://science.nasa.gov/earth/earth-observatory/sunglint-and-clouds-off-western-south-america-78107/) · [苏门答腊上空的云](https://science.nasa.gov/earth/earth-observatory/cloudscapes-over-sumatra-149044/)

本次独显测试的统计存于视频目录内的 `timings.json`。`baseline` 和 `current` 为单视口固定机位，`film` 为实际录制航线，`synchronized` 为三个独立渲染进程在同一显卡上同时运行的重叠时段。比较长帧时应取同一帧的 GPU 与主机分段数据，不宜直接相减两个独立的百分位。
