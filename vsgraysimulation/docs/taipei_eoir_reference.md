# 台北光电与红外参考专题

用 `python3 tools/prepare_taipei_eoir.py <输出目录> --gallery` 生成 G 63 多谱段专题和台北外海模型展示。场景设计器可打开生成的 `taipei-g63-eoir.vtopic.json`，并沿用现有保存或发布流程生成 `.vsimscene`。仿真主控加载已发布文件。设备上线后，Qt 或 B/S 显控通过已有的装备链接和订阅接收数据。

## 数据和材质

| 对象 | 数据和处理 |
| --- | --- |
| 台北地表 | Copernicus GLO-30 椭球高 DSM 和 Sentinel-2B 10 m 影像。专题读取 256 × 256 m 的常驻物理地形，使用已有 RGB 推定地表类别。红外反射率、发射率和热响应属于工程估计。 |
| G 63 | 复用带贴图的原模型和四轮、前门分件，体素边长约 2.456 cm。保留显示贴图。涂层、门窗等效表面、胎面和金属轮组使用独立的波段参数，前盖使用可复现的合成加热曲线。区域按体素单元中心分配。 |
| 温标件 | 两块相同可见色的面板，分别固定为 293 K、323 K。MWIR 和 LWIR 发射率设为 1，用来核对模拟辐亮度和明暗次序。 |
| AH-64、F-16、CG-57 | 独立的台北外海展示专题，复用现有体素模型和显示材质。 |

G 63 的材料数值、局部材质区域与前盖温升为合成输入。玻璃采用等效表面模型，窗后透射、真实材料光谱、车体导热和相机实测定标仍需对应数据及模型。

光学和红外参数写入现有 `material` 和 `sensor_materials`，沿用快照和场景包格式。贴图用于可见光，`rho_tv` 对源色作线性缩放，`rho_swir`、`eps_mwir` 和 `eps_lwir` 按波段独立提供。温度、太阳增温、热惯性和局部热源由现有着色器求值。纹理、碰撞和传感器射线继续使用同一份体素场景几何。

## 设备和产品

设备配置来自 `config/equipment/taipei-eoir-profiles.json`，生成后写入普通的 `.vequipment.json`。示例包含彩色 TV P0、窄视场单色 TV P4、SWIR/MWIR/LWIR P0 和 LWIR P4。设备可分别配置分辨率、视场、周期、光圈数、透过率、PSF、渐晕、积分时间、像元尺寸、噪声与量化。在当前 GPU 后端，P0 是到达孔径的场景辐亮度，P4 是经过光学、探测器和电子学处理的归一化灰度图。P4 灰度色阶可用于观察，绝对辐射比较使用 P0。

`visible_rgb: true` 仅用于 TV P0，最多 100 万像素。每帧向新版接收端传输交错排列的线性 RGB，并保留原有加权辐亮度数组。Qt 和 B/S 彩色预览使用同一曝光映射和 sRGB 显示转换。已有专题按原配置继续使用灰度通道。导出文件中的辐亮度与屏幕显示色阶是不同的数据。

带设备的参考专题采用晴空陆地，近景相机的全部地面视线落在常驻物理地形范围内。正式测量链路目前仍要求晴空陆地。外海专题通过三维视口查看。

## 复现验收

```bash
export VSGRAYSIM_TAIPEI_DATA_ROOT=/home/mte/EarthData/Taipei80km
export VSGRAYSIM_EARTH_DATA_ROOT=/home/mte/EarthData/World.earth.tms_repo
export VSGRAYSIM_VOXEL_WORKER="$PWD/build/voxel_scene"

python3 tools/prepare_taipei_eoir.py build/taipei-eoir/day --gallery
python3 tools/prepare_taipei_eoir.py build/taipei-eoir/night --utc-hour 16
build/scene_package pack build/taipei-eoir/day/taipei-g63-eoir.vtopic.json \
  build/taipei-eoir/day/taipei-g63-eoir.vsimscene

for period in day night; do
  build/gui/sim_earth_gui_tests --equipment-capture \
    "build/taipei-eoir/$period/taipei-g63-eoir.vequipment.json" "build/taipei-eoir/capture-$period"
  python3 tests/taipei_eoir_capture_check.py "build/taipei-eoir/$period" "build/taipei-eoir/capture-$period"
done
build/gui/sim_earth_gui_tests --scene-topic-still \
  build/taipei-eoir/day/taipei-eoir-gallery.vtopic.json build/taipei-eoir/gallery.png
```

验收脚本按配置将两块温标投影到各传感器像素，再比较原始 MWIR 和 LWIR 辐亮度与带内普朗克积分。模拟值包含大气路径，积分值采用真空。两者的比较用于发现单位、波段或取样错误。截图记录同时列出稳定渲染及含测量的完整周期，昼夜使用同一机位。
