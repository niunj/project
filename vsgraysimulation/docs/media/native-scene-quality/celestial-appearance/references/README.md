# 日月照片与角尺度

日面与月华参考保留作者发布的原图，冰晶日晕归档 Commons 原图的 960 像素预览。实拍地点、相机和天气与台北仿真各有差异。对照采用角直径、颜色次序和明暗分布，照片缺少绝对辐亮度和云滴谱标定。

| 实拍原图 | 来源、时间与拍摄条件 | 可核对的量 |
| --- | --- | --- |
| [近日点与远日点的太阳](solar-distance-dumitriu.jpg) | Andrei Dumitriu（Afdumitriu），罗马尼亚布加勒斯特。同一台 Orion ED80 折射望远镜与 ZWO ASI178MC 相机，左半盘拍于 2021-01-02，右半盘拍于 2021-07-05。作者把两次实际拍摄的日面各半幅拼在一起。保留原文件。[作者说明](https://commons.wikimedia.org/wiki/File:The_Sun_at_perihelion_and_aphelion.jpg) · [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | 作者列出的地日距离约 1.47 亿及 1.52 亿 km，盘径差约 3.3%。原图适于比较几何大小；摄影处理改变了日盘颜色和轮廓过渡。 |
| [薄云中的月华](moon-corona-bautsch.jpg) | Bautsch，2021-01-31，满月后约两天半。作者给出的竖直视场约 8°，白平衡 4250 K。Panasonic DC-G9，100 mm，f/4，0.5 s，ISO 200。保留原文件。[作者说明](https://commons.wikimedia.org/wiki/File:Lunar.corona.P1090816.jpg) · [CC0 1.0](https://creativecommons.org/publicdomain/zero/1.0/) | 月华由偏蓝内区过渡到偏红外缘。中心月面曝光趋于饱和，宜量取外围色带。 |
| [卷层云中的冰晶日晕](solar-halo-van-duns.jpg) | Franz van Duns，德国多特蒙德，2024-03-01 15:55 当地时间。Fujifilm GFX100S，30 mm，f/13，1/800 s，ISO 100，移轴与倾角均为零。原作者调整了曝光、色温和曲线，旋转了 0.5°，保留完整视场。图板把 ROMM RGB 转成 sRGB，并将照片投影到与渲染相同的观察角尺度。[作者说明](https://commons.wikimedia.org/wiki/File:2024-03-01_-_Cirrostratus_-_halo_(22_deg)_centered_on_sun_-_DSN2151-1.jpg) · [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) | 可量测日晕上半弧的角位置。照片未完全覆盖下方天空，图板用深灰标明。 |

## 从原图取得的量测

- 太阳原图为 2844 × 2844。对左、右半盘分别取 x 从 120 至 1329、1510 至 2719 的列，在红通道阈值 25、40、65、90（8 bit）处求每列上、下边缘。各半盘独立用稳健圆拟合。近日点与远日点的半径比依次约为 1.030、1.029、1.028、1.027。照片的轮廓会随亮度阈值移动，这一范围给出从这张拼接 JPEG 可检出的几何精度。
- 月华原图为 3840 × 3840。将原图面积平均至 960 × 960，以中心高亮且近中性的像素求月心，再以 0.025° 为环带宽度取各通道中位数。用显示编码值的 `(R−B)/(R+G+B)` 表示红蓝相对偏色，约在半径 1.2° 由负转正，约在半径 1.8° 达峰。横纵标尺均取自作者给出的约 8° 视场，因此只保留一位小数。
- 冰晶日晕实拍使用作者给出的 30 mm 焦距与成片像素尺寸，并根据 GFX100S 的 43.8 × 32.9 mm 传感器和 11648 × 8736 有效像素计算摄影射线。从太阳方向逐像素求夹角，按 0.2° 分带，实测上半弧红蓝指数的局部峰值在 22.3° 附近。角度精度约半度，受焦距标称值、透镜和日心估计影响。[相机规格](https://www.fujifilm-x.com/global/products/cameras/gfx100s/)

## 与地球测试程序对照

- [太阳实拍与台北渲染](../photo-vulkan-sun.jpg) 将每组的一月半径对齐，组内保留两日期的相对尺度。台北两帧显示像素所得盘径比约 1.034。两地摄影、透镜和曝光不同，日面颜色与白点不能逐像素对应。[边缘拟合与像素量测](../photo-disc-measurements.json)
- [月华实拍与修改前后画面](../photo-vulkan-moon.jpg) 保留原始色调，均按约 8° 竖直视场裁成方图。旧版台北月边缺少独立暖色带。新版出现较弱的暖边，峰位约 1.0°、红蓝指数 +0.025，摄影约 1.8°、+0.172。指标是各环 RGB 中位数归一化后的红蓝差，沿半径以 0.05° 高斯平滑。与内区 0.37–0.55° 和外区 3.0–3.6° 比较峰的突出程度。三幅图的云滴分布和曝光未经实测匹配，颜色读数用于比较环带形态。[同角度环带量测](../photo-ring-measurements.json)
- [冰晶晕实拍与地球测试程序](../photo-vulkan-ice-halo.jpg) 使用相同角尺度，白天、夜晚分别固定机位和曝光。冰相由原生高层扁薄云对象近似，六角冰晶 60° 两侧面折射的最小偏折角来自 `2 asin(n/2) − 60°`。650、550、450 nm 的实际冰折射率分别为 1.3080、1.3110、1.3157，对应 21.69°、21.92°、22.27°。对有限日月盘、像素范围和设定 0.20° RMS 晶面不规则引起的模糊作近似滤波。3.6% 的单次散射能量份额是引擎冰相参数；环带对比度随云深、覆盖、照明和太阳高度变化。此处验证普通 22° 晕的主要几何与色散。[冰的实测光学常数](https://atmos.uw.edu/ice_optical_constants/) · [冰晶折射几何](https://www.atoptics.org.uk/halo/circ1.htm) · [环带量测](../ice-halo-measurements.json)

## 补充观测

- Soumyadeep Mukherjee 在印度加尔各答用同一地点、600 mm 焦距、Nikon D5600 拍摄多次满月。摄影者报告 2021-05-26 和 2020-10-31 的月盘直径相差近 15%。每个日期采用 225 张叠加，适用于盘径比对。[USRA 收录的原作者记录](https://epod.usra.edu/blog/2021/09/the-moons-journey-apogee-to-perigee.html)
- Lauri Kangas 于 2007 年 1 月在加拿大安大略的薄云中看到月华，短曝光帮助确定月盘大小。该次内华盖红边的直径约为九个月盘，折合半径约 2.25°。随云变化，可以出现不同于上表照片的角尺寸。[摄影者记录](https://www.atoptics.org.uk/droplets/corim26.htm)
- 在高空清澈空气里，机翼遮住太阳后可只留下微弱散射。Elmar Schmidt 于 2011-06-20 在德国南部上空约 12 km 拍摄的两张机窗照片也显示了玻璃划痕带来的相机眩光。[高空机窗实拍](https://www.atoptics.org.uk/fz657.htm)
- 薄云中的日华可与可辨的太阳盘同框。Kevin Boyle 在英格兰 Stoke-on-Trent 附近的荚状高积云中记录到三道色环；网页另含有标明的模拟插图。世界气象组织给出华环内蓝外红的色序；经典冰晶晕内缘偏红，角半径约 22°。[荚状云日华](https://www.atoptics.org.uk/fz118.htm) · [WMO 云图集・华](https://cloudatlas.wmo.int/en/corona.html) · [WMO 云图集・22°晕](https://cloudatlas.wmo.int/22-halo.html)

## 复算照片与渲染对照

在项目根目录运行。三个脚本均直接读取上述摄影及地球程序的实拍帧。照相机 ICC 转换、角尺度重投影、亮度阈值、环带选取和 RGB 统计均在脚本中。依赖 NumPy、SciPy、Pillow 和 Noto Sans CJK。

```sh
data=build/celestial-appearance
media=docs/media/native-scene-quality/celestial-appearance
refs="$media/references"
python3 tools/earth/compare_celestial_disc_photo.py "$refs/solar-distance-dumitriu.jpg" "$data/after/jan-sun/frame-4/color.ppm" "$data/after/jul-sun/frame-4/color.ppm" "$media"
python3 tools/earth/compare_celestial_corona_photo.py "$refs/moon-corona-bautsch.jpg" "$data/before/moon-aureole-edge/frame-4/color.ppm" "$data/after/moon-aureole-edge/frame-4/color.ppm" "$media"
python3 tools/earth/compare_celestial_ice_halo.py "$refs/solar-halo-van-duns.jpg" "$data/ice-control-frame" "$data/ice-after" "$media"
```

冰晕对照使用一对相同来源的地球程序。在对照构建中只把 `native_voxel_volume_cloud.glsl` 的 `nativeCloudIceHaloShare` 设为零，正式构建保留 0.036。在相同场景和相机下分别使用 `tools/earth/capture_celestial_appearance.py --ice` 抓片。以地球程序报告的日月经投影后的中心采样，各半径取 720 个方位，沿半径每 0.05° 取样。以两版线性 HDR 差值的方位第 90 百分位定位有云弧段。台北连续薄冰云样本中，日晕与月晕的亮度峰分别为 22.10° 与 22.15°；日间红、绿、蓝分别为 21.85°、22.10°、22.45°，月间分别为 21.85°、22.15°、22.50°。两种无云对照的线性亮度全帧最大差均为零。摄影的红蓝偏色峰与引擎分通道额外散射峰用于核对角带与色散次序，它们是不同的观测量。
