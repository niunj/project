# 凯库拉目标体素检查

固定机位见 `tools/earth/review_voxel_targets.py`。使用现有凯库拉漫游包和本地模型，UTC 为 2026-12-08 00:00，晴天，曝光倍率 1。摆放位置是展示设定。CG-57 使用 RadarRig 舰体 OBJ，不含独立旋转天线。建筑使用本地 Bunker 掩体。

## 重现

从项目根目录执行。输出目录只存可重建的场景、归档、帧与诊断记录。

```bash
cmake --build build/no-vsg-product --target vsgraysim_native_export vsgraysim_native_view vsgraysim_earth
python3 tools/earth/review_voxel_targets.py build/target-surface --bake
build/no-vsg-product/gui/native_earth/vsgraysim_earth --native-roam build/target-surface/car.roam.json
```

可用 `--targets car air building ship` 选择样本，用 `--modes outer cut grid` 选择输出。首次运行若只需要交互窗口，把 `--bake` 换成 `--only-bake`。复拍可复用归档。脚本在发生三角表面回退时报告失败。窗口仅对显式提供 `inspection` 的漫游配置启用检查。C 切换剖面，X 轮换局部坐标轴，R 翻转保留侧，方括号按一个网格移动，按住 Shift 为十格。在切面上单击右键，标题栏会显示所点位置在局部 X、Y、Z 轴上的连续占用跨度。

## 如何读图

- outer 是体素外观。正常显示可使用细化的源表面，原来的物理网格保持不变。
- cut 在原始格距归档上做解析剖切，保留外壳、窗户及模型自带的可见内部构件。仅有表面数据的部位可能没有封口。
- grid 用物理分辨率发布指定目标，切面显示被占用的格子。橙色代表普通占用，青色代表主表面识别为玻璃的占用。斜纹用于辨识切面，间距不是量尺。该配色只用于合成诊断画面，不代表反射率或材料类别测量。
- 使用 `vsgraysim_native_export scene-section SCENE OUTPUT OBJECT` 为指定对象生成物理分辨率归档。普通细分外观归档可能不包含内部占用，不可直接用来读物理跨度。使用 `--section OBJECT AXIS POSITION --section-occupancy` 检查所载网格。方位和位置在物体局部坐标系定义。
- `frame.txt` 记录 section-cell-m。中心 CPU 射线命中指定实体切面时，section-centre-span-local-m 记录该格沿本地 X、Y、Z 方向到首个空格为止的连续占用跨度。中心穿过空腔时不报告数值。SDK 的 nativeOccupiedSpan 可对拾取到的任意格执行同样的检查。

体素占用取决于导入网格、格距和内部填充策略。G 63 使用空壳导入，其余三个样本启用内部填充。单层蒙皮也可能占一格，多件相邻构件也可能连成整段。这里的跨度不能用作实物钢板厚度、墙厚或内部设备布局的依据。诊断不写入物理体素、碰撞、断裂或传感器状态。

## 未剖切的座舱与室内照明

G 63 有原始座椅、方向盘、门板等网格。掩体有原始内墙和真实几何开口。以下命令为这两种模型生成**未剖切**的内部机位和同曝光的开关灯对照。首次使用加 `--bake`，复拍时去掉该选项。

```bash
python3 tools/earth/review_voxel_targets.py build/target-surface --targets car building --bake --interiors --fine-car --height 1080 --label cabin
build/no-vsg-product/gui/native_earth/vsgraysim_earth --native-roam build/target-surface/car.interior.roam.json
build/no-vsg-product/gui/native_earth/vsgraysim_earth --native-roam build/target-surface/building.interior.roam.json
```

L 开关灯。车内 1 看仪表台，2 看座椅，3 看车外。掩体 1 看室内，2 看室外。带 `--fine-car` 的车内视图在仪表台和方向盘附近使用四倍细分，显示格距约 6.14 mm，其余区域使用二倍细分，约 1.23 cm。原车物理网格仍为 2.46 cm。该视图不开放格距测量。另一个 `car.roam.json` 使用物理归档，可在剖切时测量、开关灯。精细视图显式申请 384 MiB 体素页软预算，受设备、并发视口及显存压力限制。常规视口保留原预算。

在漫游配置或正式地球视图的天空配置中，可为 `point_lights` 提供挂载对象。例如

```json
{"point_lights":[{"object":"building","position_m":[-0.6,2.28,-1.38],"intensity_linear_rgb":[9,6.3,4.2],"radius_m":0.18,"range_m":5.5}]}
```

给出 object 时，position_m 为该体素对象的本地米制坐标，按每帧实例位姿换算。省略对象时使用场景坐标。灯位和强度是示例设定，并非实物照度标定。地球测试程序也可以多次传入 `--object-light OBJECT X Y Z R G B RADIUS RANGE`。同一视图至多 8 盏。诊断剖切只移除观察射线上的遮挡，实际墙体仍参与照明遮挡。GPU 回归分别检查内灯、墙外灯、密闭墙、打开窗洞、封回窗洞，并核对深度和 ID。该实验不验证真实玻璃的光谱透射，也不修改传感器。

## 按模型局部范围细化

场景对象可以在 source_clipped 表面上配置一个精细区域。以下为凯库拉 G 63 的仪表台设置，坐标单位为米，随车体运动。

```json
{
  "native_voxel_surface": true,
  "visual_surface_texels": true,
  "visual_surface_fine_texels": true,
  "visual_voxel_subdivision": 2,
  "visual_detail_region": {
    "min_m": [-0.86, 0.72, 0.29],
    "max_m": [0.86, 1.54, 1.18],
    "subdivision": 4
  }
}
```

基础细分可设 2 或 4，精细区必须选更大的 4 或 8。导入时检查范围、各轴格数和页目录上限。按原始格中心分配归属，含下界且不含上界。每个原始格的切片只进入一套显示页，沿格子边界衔接。两套页共用对象 ID 和变换，纯位姿变化继续复用两套页。发布物理剖面时仅保留原始网格。细分时为有足够源贴图信息的高频区域分配 8×8 局部色块。相邻且材料差异明显的薄面可分层保留。原始部件、几何、贴图仍限定能辨认的细节。

F-16 使用 4 倍整体和 8 倍座舱罩区域，CG-57 使用 2 倍整体和 4 倍上层建筑区域。原机、舰模型不提供完整内部舱室布局，外观细化不会生成隔舱或设备。建筑样本以原始内墙和窗口验证遮挡。更换资产时用模型局部尺寸配置范围，重新生成显示归档，保持物理导入参数不变。

## 室内外光照

室外保留 4 m 间距的辐射探针。相机进入非地形实体的局部包围盒或外侧 1 m 范围、且最长轴至少 32 格时，额外启用 0.5 m 间距的 8×4×8 探针。细网格跟随视点在世界空间滚动，边缘按距离和样本置信度混合。每个探针追踪 16 个方向、最多三段漫反射路径。记录六个方向的辐照和距离矩，剔除以背面为主的采样。静止时复用，灯、遮挡或光向改变时刷新受影响的探针。近景网格 GPU 数据约 88 KiB，不含更新队列和屏幕空间缓存。

太阳、月亮、局部灯及间接光都使用体素场景遮挡查询。每段只处理最近的一块玻璃，考虑覆盖、菲涅耳损失和吸收。不透明遮挡可提前终止。太阳可见性缓存保留标量透过率，局部灯和间接光路径保留 RGB。暂未处理多片玻璃堆叠的完整光谱传输和焦散。门窗是否通光取决于输入模型和原始材料。诊断切面不作为照明开口。
