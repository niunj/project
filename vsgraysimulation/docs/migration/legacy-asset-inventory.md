# 旧格式模型与迁移风险

实体文件 29 个；格式统计 `{'.vsgb': 21, '.osg': 1, '.osgb': 6, '.ive': 1}`。

只确认文件、显式替代路径和引用证据，不把同名 OBJ/GLB 当作等价模型。所有资产仍需外观、部件、物理与传感器验收。

| 资产 | MiB | 风险 | 显式替代 | 引用位置 |
|---|---:|---|---|---|
| `models/AGM-114/AGM-114.obj.vsgb` | 0.18 | derived_cache_with_source_candidate | 未找到 |  |
| `models/AGM-114/plume.osg` | 0.00 | usage_or_conversion_unresolved | 未找到 |  |
| `models/AH-64/AH-64.obj.vsgb` | 1.51 | derived_cache_with_source_candidate | 未找到 |  |
| `models/AH-64/AH-64.osgb` | 3.70 | usage_or_conversion_unresolved | 未找到 |  |
| `models/AH-64/AH-64.vsgb` | 6.61 | referenced_without_explicit_replacement | 未找到 | config/earth/unified-scene.vscene.json:89 (exact_path)<br>tools/prepare_taipei_eoir.py:153 (exact_path) |
| `models/AxisTest/AxisTest.obj.vsgb` | 0.19 | derived_cache_with_source_candidate | 未找到 |  |
| `models/Bunker/Bunker.obj.vsgb` | 0.09 | derived_cache_with_source_candidate | 未找到 |  |
| `models/CG-57/RadarRig/antenna.obj.vsgb` | 0.40 | derived_cache_with_source_candidate | 未找到 |  |
| `models/CG-57/RadarRig/hull.obj.vsgb` | 20.02 | derived_cache_with_source_candidate | 未找到 |  |
| `models/CG-57/cg57.osgb` | 24.04 | usage_or_conversion_unresolved | 未找到 |  |
| `models/CG-57/cg57.vsgb` | 54.74 | referenced_without_explicit_replacement | 未找到 | config/deployment/catalog.json:8 (exact_path)<br>config/earth/taipei-coast-ocean-reference-boat.vscene.json:85 (exact_path)<br>config/earth/taipei-coast-ocean.vscene.json:63 (exact_path)<br>config/earth/taipei-integrated-reference.vscene.json:62 (exact_path)<br>config/earth/taipei-integrated.vscene.json:63 (exact_path)<br>config/earth/taipei-ocean-reference-boat.vscene.json:71 (exact_path)<br>config/earth/taipei-ocean.vscene.json:49 (exact_path)<br>config/earth/taipei-service-coast.vscene.json:119 (exact_path)（完整列表见 JSON） |
| `models/F-16/F-16.obj.vsgb` | 0.42 | derived_cache_with_source_candidate | 未找到 |  |
| `models/HJ-10/HJ-10.ive` | 12.05 | usage_or_conversion_unresolved | 未找到 |  |
| `models/HJ-10/HJ-10.osgb` | 12.05 | usage_or_conversion_unresolved | 未找到 |  |
| `models/M1A2/M1A2.obj.vsgb` | 0.59 | derived_cache_with_source_candidate | 未找到 |  |
| `models/M1A2/M1A2.osgb` | 16.18 | usage_or_conversion_unresolved | 未找到 |  |
| `models/MQ-9/MQ-9.obj.vsgb` | 1.65 | derived_cache_with_source_candidate | 未找到 |  |
| `models/MQ-9/MQ-9.osgb` | 12.48 | usage_or_conversion_unresolved | 未找到 |  |
| `models/MQ-9/MQ-9.vsgb` | 18.86 | referenced_without_explicit_replacement | 未找到 | config/earth/unified-scene.vscene.json:50 (exact_path)<br>tests/earth_unified_capture.cpp:4146 (exact_path) |
| `models/OceanDemo/assumed-seabed.osgb` | 0.86 | usage_or_conversion_unresolved | 未找到 |  |
| `models/OceanDemo/assumed-seabed.vsgb` | 1.92 | referenced_without_explicit_replacement | 未找到 | config/earth/taipei-coast-ocean-reference-boat.vscene.json:52 (exact_path)<br>config/earth/taipei-ocean-reference-boat.vscene.json:38 (exact_path)<br>config/earth/taipei-service-coast.vscene.json:86 (exact_path)<br>config/earth/taipei-underwater-survey.vscene.json:78 (exact_path) |
| `models/RealPlatforms/Alvin/alvin.obj.vsgb` | 0.63 | derived_cache_with_source_candidate | 未找到 |  |
| `models/RealPlatforms/Falcon9-SWOT/fairing-port.obj.vsgb` | 0.12 | derived_cache_with_source_candidate | 未找到 |  |
| `models/RealPlatforms/Falcon9-SWOT/fairing-starboard.obj.vsgb` | 0.12 | derived_cache_with_source_candidate | 未找到 |  |
| `models/RealPlatforms/Falcon9-SWOT/falcon9-stage1.obj.vsgb` | 3.15 | derived_cache_with_source_candidate | 未找到 |  |
| `models/RealPlatforms/Falcon9-SWOT/falcon9-stage2.obj.vsgb` | 2.20 | derived_cache_with_source_candidate | 未找到 |  |
| `models/RealPlatforms/Falcon9-SWOT/swot-bus.obj.vsgb` | 1.71 | derived_cache_with_source_candidate | 未找到 |  |
| `models/RealPlatforms/Falcon9-SWOT/swot-solar-left.obj.vsgb` | 0.35 | derived_cache_with_source_candidate | 未找到 |  |
| `models/RealPlatforms/Falcon9-SWOT/swot-solar-right.obj.vsgb` | 0.35 | derived_cache_with_source_candidate | 未找到 |  |

## 迁移顺序

当前唯一默认验收地区是凯库拉；台北配置仅作为历史兼容引用保留在清单中，不代表当前样板加载了这些目标。模型/部署目录引用应优先于纯历史场景引用处理。

1. 正式配置明确引用但没有显式原生替代的资产：先确定源模型与分部件/材质映射。
2. 已有显式替代的资产：同机位检查尺寸、轴向、材质、动画和传感器结果后再切换。
3. `*.obj.vsgb` 等派生缓存：核对对应原模与生成规则，不能仅凭后缀批量删除。
4. 无明确引用的资产：补查动态路径、用户场景和旧发布包，暂不认定为可删除。
