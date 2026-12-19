# 台北长焦月面与天平动

近满月时，海与陨石坑在盘面内的位置仍会随日期和观察地点移动。地球测试程序采用 UTC、月地轨道和观察点共同决定的月固经纬度采样已有 LROC/LOLA 图集。月下太阳的位置还考虑从观察点与从月球看太阳的方向差，用于确定亮暗分界以及地形受光方向。[NASA 月球图集](https://svs.gsfc.nasa.gov/4720/) · [NAIF 月球姿态参数](https://naif.jpl.nasa.gov/pub/naif/generic_kernels/pck/pck00011.tpc)

## 星历核对

台北站点为 25.078°N、121.772°E，椭球高 0 米。JPL Horizons 采用 DE441 及 MOON_ME 坐标系。表中单位为度，经度向东为正。

| 2026 UTC | Horizons 盘心经度 | Horizons 盘心纬度 | Horizons 月下太阳经度 | Horizons 月下太阳纬度 |
| --- | ---: | ---: | ---: | ---: |
| 1 月 3 日 16:00 | 3.7233 | −5.3733 | 0.1882 | −1.3011 |
| 1 月 14 日 16:00 | 0.6980 | 6.6997 | 226.5562 | −1.1406 |
| 7 月 6 日 04:00 | 352.0500 | −2.5037 | 283.2809 | 1.1577 |
| 9 月 27 日 11:12 | 356.0944 | −4.0637 | 345.8242 | −0.8982 |

四个样本中，本引擎的盘心经度、纬度与表值分别相差最多 0.016°、0.037°，月下太阳的经度和纬度相差最多 0.020°、0.002°。使用 IAU 的 13 项周期项及岁差转换；UTC 近似星历时，现代日期约引入 0.01° 的月球自转角差。本项目内嵌的月表全景宽度为 512 像素，每个赤道纹素约覆盖 0.70°。高于此采样密度的精细地貌仍需要更高分辨率的源资产。[JPL 原始观测表](horizons-lunar-surface.txt)

## 渲染核对

2021 年 5 月 26 日与 2020 年 10 月 31 日的近满月均在台北拍摄，月球高度接近 24°。两版逐组使用相同 UTC、台北地形、晴空、3.5° 垂直视场及曝光 12。图板裁出 216 × 216 个原始显示像素。脚本另用回执里的相机投影和月固坐标将每个像素反投影到原图集，仅在向光且靠近盘面中心的部分，将预计的反射亮度与实际 Vulkan 绿色通道 HDR 读回计算相关系数。这检验经纬方向及纹理摆放，无法据此判断月面绝对辐亮度。[原像素对照](lunar-libration.jpg) · [角度、纹理对应与程序版本](lunar-libration.json)

在 2021 年 5 月的 19,696 个受光像素上，图集对应的亮度相关系数从 0.922 提升到 0.99996。2020 年 10 月的盘心在北纬 4.38°，天平动更明显，15,280 个受光像素的相关系数从 0.818 提升到 0.99998。

```sh
python3 tools/earth/capture_celestial_appearance.py build/celestial-season-weather/lunar-libration-before --executable build/celestial-season-weather/earth-before --device 'RTX 4060' --only may-moon oct-moon
python3 tools/earth/capture_celestial_appearance.py build/celestial-season-weather/lunar-libration-after --device 'RTX 4060' --only may-moon oct-moon
python3 tools/earth/compare_lunar_libration.py build/celestial-season-weather/lunar-libration-before build/celestial-season-weather/lunar-libration-after docs/media/native-scene-quality/celestial-season-weather
```
