# 原生体素显示、光照与局部细化

适用于自研 Vulkan 渲染器、原生地球测试程序和共用该渲染器的 SDK 视口。以下参数控制显示，物理占用、碰撞、传感器及剖切沿用场景的权威体素。

## P23 可见性与材质

主射线发布 8×8 命中摘要。GPU 为地表、目标、混合覆盖分别压缩材质任务，16×16 合并只用于绘制。玻璃可与不透明表面出现在同一条射线上，单独提交玻璃覆盖列表。超过设备单轴派发上限时按二维索引读取同一份列表，末行拒绝越界任务。裁剪视口没有完整摘要时仍使用直接路径。

开启 VSGRAYSIM_NATIVE_GPU_PASS_TIMINGS=1 后，frame.txt 的 visible-material-groups 表示有效材质工作组数量，glass-tiles-submitted 表示玻璃候选块数量。两者都不表示逐像素实际命中数。

## P24 世界空间光照

外部探针间距 4 m，每个探针 16 个方向。室内细网格间距 0.5 m，每个探针 32 个方向。两套网格分开缓存 4×4×4 探针块。相机移动时可恢复仍有效的旧块。复用局部灯可见度时，投影只负责定位候选记录，还须通过世界位置、实例、格号、法线、距离档、灯掩码和遮挡场版本检查。改变光强时重新计算辐射。

开启 VSGRAYSIM_REFERENCE_RECEIVERS=1 可以停用移动时的局部灯历史。receiver-history-eligible 只表示存在可查的上一帧，不能用作逐像素命中率。多灯、全分辨率且预算足够时才构建历史，双缓冲上限为 192 MiB 和可缓存预算四分之一中的较小值。超预算时重算。近场复用存在有限空间误差，检查细阴影应同时保留关闭复用的对照。

## P27 局部细节资产

在使用 source_clipped 表面的目标对象上，可按模型局部坐标以米指定多个显示区。下面三个区域来自凯库拉 G 63 样例。

```json
{
  "visual_voxel_subdivision": 2,
  "visual_detail_regions": [
    {"min_m":[-0.86,0.72,0.29],"max_m":[-0.055,1.54,0.72],"subdivision":8},
    {"min_m":[-0.86,0.72,0.72],"max_m":[-0.055,1.54,1.18],"subdivision":4},
    {"min_m":[-0.055,0.72,0.29],"max_m":[0.86,1.54,1.18],"subdivision":4}
  ]
}
```

- 单区旧字段 visual_detail_region 仍可使用。两种格式互斥。多区支持 1 至 16 个区域，局部目录合计最多一百万个砖槽位，单轴与总格数另有上限。
- 以物理格中心按左闭右开区间划分归属。裁到物体边界后，空区或重叠父格会被拒绝。各区使用自己的原点和页目录，保留同一对象标识。
- 局部倍率相对物理格计算，必须为大于基础显示倍率的二次幂，最大 32。资产自身的贴图或几何信息不会因更密的采样而增加。局部目录仍随资产发布，尚无独立的逐区磁盘缺页加载。

## P28 时域重建与 P29 环境

SDK 使用 Viewport::setRenderScale。原生测试程序用 --readback display --render-scale 0.75 将 1440×810 的内部图像重建至 1920×1080。默认倍率 1。仅支持合成显示输出，物理剖切检查保持原分辨率。重建按对象与深度筛选 4×4 邻域，限制颜色过冲，以八相位抖动积累历史。

陡坡材质用世界空间三轴投影混合微细节。积雪根据风向调整雪纹、法线和粗糙度。湿岸边界使用海面低频波的相位和振幅，保留潮湿带。上述材质变化不写回测绘高程和水动力数据。

## 复现

从项目根目录运行。临时目录只存验证归档与截图，原始资产仍由 models 管理。

```sh
out=$(mktemp -d)
python3 tools/earth/review_voxel_targets.py "$out" --targets car --interiors --fine-controls --height 1080 --bake --label native
python3 tools/earth/review_voxel_targets.py "$out" --targets car --interiors --fine-controls --height 1080 --render-scale 0.75 --label tsr
ctest --test-dir build/no-vsg-product --output-on-failure -R 'voxel_runtime_material_tiles|render_native_voxel_lighting|render_native_voxel_query_gpu|render_native_solid_publication|native_physics_contracts|voxel_earth_sensor_consistency|earth_voxel_physics|render_native_voxel_query$|voxel_runtime_frames'
```

相机取自凯库拉样板与验证脚本，UTC 2026-12-08 00:00，曝光系数 1。G 63 位置和车内灯是测试配置，未做实车测光。
