# 台北天空的日月盘与光晕

地球测试程序在 RTX 4060 Laptop 上实拍了新版和旧版各 18 个 1920 × 1080 画面。每组固定观察位置、相机矩阵、UTC、天气、视场和曝光。地形取自台北 80 km 新数据，天气为试验设定。四张对照图保留程序原始显示颜色，边缘和亮度从色调映射前的 GPU 浮点读回测量。

## 季节、日月视直径

一月和七月都在台北当地 08:00 朝东偏南 102° 拍摄，同一相机仰角 19°。太阳高度从 15.19° 变为 36.12°。换成长焦追踪天体可以看清日月本体的大小差别。[固定机位季节对照](seasonal-sky.jpg) · [同焦距盘面像素裁切](orbital-discs.jpg)

| 天体 | 拍摄 UTC | 线性像素量得的直径 | 引擎回报的几何直径 |
| --- | --- | ---: | ---: |
| 太阳 | 2021-01-02 07:04 | 32.46′ | 32.52′ |
| 太阳 | 2021-07-05 08:50 | 31.39′ | 31.45′ |
| 月亮 | 2021-05-26 19:15 | 33.56′ | 33.63′ |
| 月亮 | 2020-10-31 20:23 | 29.56′ | 29.61′ |

长焦视场固定为垂直 3.5°，四次天体高度均约 24°。在预计盘心四周的 192 个方位独立测量亮度下降最快的边缘，剔除月缘地形和未照亮部分对拟合的离群值。晴空日盘的冬夏直径差为 3.40%，两个指定日期的月盘直径差为 13.56%。月面曝光固定为 12，日面曝光为 0.28。拍摄日期与实拍摄影师的对照取自同一组 UTC 日期，观测地点和时刻有所不同。月盘取样时刻避开月食。[实拍来源、角尺度与拍摄条件](references/README.md)

在同一台北观察点，3.5° 长焦还记录了盈月牙、近上弦和近满月，月亮高度均接近 24°，曝光均为 12。另一组于同一天台北当地 06:02 与 09:24 分别追踪太阳，清晨的直射光更暖，低空折射使盘心向上移动。[三种实际月相](lunar-phases.jpg) · [高低太阳](solar-elevation.jpg) · [月相和太阳高度读数](phase-height-measurements.json)

## 晴空、霾和云边

光晕系列取自穿云航线起飞后第 70 秒的相机位置。日间为台北 07:28 左右，夜间为 19:13 左右。固定风速 8 m/s，晴空能见度 36 km，霾为 5.5 km。云顶薄边使用原航线同一套云场，观测方向穿过可部分透光的云。日间曝光 0.64，夜间 7000，此时明亮月盘会过曝，适合观察外侧弱光。[62° 日夜常规视角](weather-wide.jpg) · [8° 日夜光晕特写](weather-aureole.jpg)

下表为距盘心 0.4° 和 3.5° 的环上**中位线性亮度之比**，表示天体附近相对于较远天空有多亮。该比值受云的位置、月相和曝光前天空背景影响。8° 特写的完整数据保留每个采样半径的亮度及 10%、90% 分位。[逐帧读数与径向采样](measurements.json)

| 天体与天气 | 旧版 | 新版 |
| --- | ---: | ---: |
| 太阳 · 晴空 | 1.10 | 1.05 |
| 太阳 · 霾 | 1.10 | 1.30 |
| 太阳 · 云边 | 1.02 | 3.70 |
| 月亮 · 晴空 | 1.01 | 1.04 |
| 月亮 · 霾 | 1.00 | 1.27 |
| 月亮 · 云边 | 1.00 | 2.32 |

## 与照片比对

同样的物理量可以在不同地点对照。太阳比较采用同一摄影者、同一焦距的近日与远日照片。月华比较采用约 8° 视场的实拍和仿真原片，盘心以外的曲线用于检查冠的颜色和角尺度。照片的曝光和云粒参数未标定。[实拍与仿真日盘](photo-vulkan-sun.jpg) · [实拍与仿真月华](photo-vulkan-moon.jpg) · [摄影署名和采样条件](references/README.md)

8° 月华特写的暖色峰半径为 1.04°，参考照片为 1.79°。台北帧的红蓝指数峰值为 +0.025，实拍为 +0.172。近月的蓝白散射和外侧弱暖色可分别辨认，但真实照片的彩色月华更宽、更鲜明。两次观测的水滴谱、相机响应和曝光不同。[照片与仿真径向色度取样](photo-ring-measurements.json)

## 22° 冰晶光晕

在相同台北地形上，额外启用 6.0–7.6 公里高的薄冰云。两组对照各自保持同一套源码、天气、观察位置与曝光，单独将冰晶折射能量份额从 0.036 切换到 0。海拔 1623 米的原镜头只有少量云丝穿过 22° 环，原曝光仅能见到较短的弱弧。另一镜头位于海拔 5750 米，靠近薄冰层，下方与上方的云丝都落到 22° 附近。连续云层留下明亮的日晕和月晕，云层变薄处的弧也随之变淡。以下 PNG 完整保留地球测试程序 1920 × 1080 色调映射后的像素。[原始日晕全帧](sun-ice-1080p.png) · [原始月晕全帧](moon-ice-1080p.png) · [与实拍同角度对照](photo-vulkan-ice-halo.jpg)

严格消融的线性亮度环峰日间为 22.10°、月夜为 22.15°。日间红、绿、蓝通道峰值依次为 21.85°、22.10°、22.45°，对应内红外蓝。晴空日夜两张线性 HDR 帧在开关冰晶路径后均逐像素相同。[冰晶晕角度与消融测量](ice-halo-measurements.json)

## 复现

在项目根目录保持两个二进制、场景快照及驱动一致，可执行下列命令。需要 NumPy、SciPy、Pillow 和系统 Noto Sans CJK 字体。

```sh
python3 tools/earth/capture_celestial_appearance.py build/celestial-appearance/before --executable build/celestial-appearance/earth-before --device 'RTX 4060'
python3 tools/earth/capture_celestial_appearance.py build/celestial-appearance/after --executable build/gui/sim_earth_gui_tests --device 'RTX 4060'
python3 tools/earth/capture_celestial_appearance.py build/celestial-appearance/phase-height --supplement --device 'RTX 4060'
python3 tools/earth/capture_celestial_appearance.py build/celestial-appearance/ice-after --ice --device 'RTX 4060'
python3 tools/earth/build_celestial_halo_control.py
python3 tools/earth/capture_celestial_appearance.py build/celestial-appearance/ice-control-frame --executable build/celestial-appearance/ice-control/earth-no-ice --ice --device 'RTX 4060'
python3 tools/earth/analyze_celestial_capture.py build/celestial-appearance/before build/celestial-appearance/after docs/media/native-scene-quality/celestial-appearance --phase-height build/celestial-appearance/phase-height
```

场景为 `build/native-visual-modules/scenes/taipei-80km-ocean.vxdraw`，SHA-256 `99fd46a42db4e158f3d07735447d0bbe936e70e7915d4b88e88eebd2c242ecfe`。旧版程序 SHA-256 `420211dd260c5456a1db1340713a872683cc54c196cd3b73a36cecdfcb46d40b`，新版 `9499b689da77c8e514738a9ef96e05f4907bf8e309b00565ac0851921a0eb42a`。

地球测试程序、天文、大气、云海及时间重投影五项回归验证通过。[验证记录](regression.log)
