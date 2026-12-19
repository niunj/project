# 台北 · 六种天气下的太阳与月亮

两组观察均位于松山起飞穿云航线的同一处，局部坐标东 −16154.39 m、上 1623.18 m、南 1757.30 m。日间为台北当地 2026-09-26 07:28:10，夜间为当天 19:13:10。夜间接近满月。常规镜头朝 101°、仰 11°，垂直视场 54°。日间曝光 0.64，夜间曝光 7000，各自跨天气、版本固定。夜景曝光用于观察微弱云光，晴空中明亮月面会在显示图里过曝；下列测量均取曝光之前的浮点原图。三维地形使用台北 80 km 新数据，天气均为受控设定。降雪专用于检查雪幕遮光，未使用台北当时的降雪观测。

[日间常规视场](sun-weather.jpg) · [夜间常规视场](moon-weather.jpg) · [太阳修改前后特写](sun-weather-detail.jpg) · [月亮修改前后特写](moon-weather-detail.jpg)

## 盘缘对比

8° 镜头仍使用同一观察位置与曝光，朝 101°、仰 23.2°。每个像素通过实际相机投影还原视线，按与太阳或月亮方向的夹角取样。下表取视半径 88–94% 的内环与 112–118% 的外环，给出两圈线性 HDR 亮度中位数之比。接近 1 表示盘缘与周围云层难以区分。宽广的云底亮斑可能在盘缘消失后依旧可见。完整数据另附盘心 0.11° 内与半径 0.50–0.70° 环带的亮度、RGB 及相机记录。[逐帧测量](weather-readings.json)

| 天气 | 能见度 km | 云底／云顶 m | 太阳旧版 → 新版 | 月亮旧版 → 新版 |
| --- | ---: | ---: | ---: | ---: |
| 晴空 | 36 | — | 10.028 → 10.028 | 16,771.520 → 16,794.490 |
| 霾 | 5.5 | — | 5.271 → 5.271 | 7,938.483 → 7,950.973 |
| 云顶薄边 | 36 | 850／2700 | 1.144 → 1.124 | 275.061 → 200.302 |
| 阴天 | 18 | 2150／4300 | 1.024 → 1.024 | 4.486 → 1.000 |
| 降雨 | 5.8 | 2070／5400 | 1.001 → 1.000 | 5.572 → 1.000 |
| 降雪（设定） | 2.8 | 2070／4400 | 0.999 → 0.999 | 2.586 → 1.000 |

## 同一月亮在云下、云中和云上

只沿同一地点的竖直方向移动相机，保持仰角、焦距、曝光、UTC 和云场相同。每个高度另拍一帧晴空，保留同样的空气湿度、18 km 能见度、风和云层高度参数，仅将云量和阴天覆盖设零，作为同海拔分母。表中相对信号为（闭合云盘心 − 周围云天）／（晴空盘心 − 周围晴空），包括视线上成片云和局部体积云的影响，强散射时局部背景也会影响估计。[三高度对照](moon-altitude.jpg) · [线性 HDR 数据](moon-altitude-measurements.json)

| 高度 | 云层位置 | 相对同海拔晴空的盘心净信号 |
| ---: | --- | ---: |
| 1623 m | 云下 | 0.001% |
| 3200 m | 云内 | 0.000% |
| 5200 m | 云顶上方 | 100.000% |

降雨量为 12 mm/h，降雪输入为 3.6 mm/h，六组水平风速均为 8 m/s。薄云镜头取自原航线实际穿过的一片云边。阴、雨、雪均从云底下方观察。

## 复现

在仓库根目录执行。需要已构建的两个地球测试程序、原场景归档、独显、NumPy、SciPy、Pillow 和 Noto Sans CJK 字体。

```sh
python3 tools/earth/capture_celestial_weather.py capture build/celestial-season-weather/weather-before --executable build/celestial-season-weather/earth-before
python3 tools/earth/capture_celestial_weather.py capture build/celestial-season-weather/weather-after
python3 tools/earth/capture_celestial_weather.py capture build/celestial-season-weather/weather-after --altitudes
python3 tools/earth/capture_celestial_weather.py report build/celestial-season-weather/weather-before build/celestial-season-weather/weather-after docs/media/native-scene-quality/celestial-season-weather
```
