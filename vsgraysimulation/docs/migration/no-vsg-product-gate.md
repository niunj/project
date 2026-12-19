# 旧图形依赖剩余清单

只读快照；不将缺少编译证据的文件判定为可删除。归档和第三方源码不在产品源码扫描范围。

文件分类：`{'other_configured_target': 33, 'no_build_evidence_not_proven_unused': 110, 'product_reachable': 119, 'public_header': 42}`。严格检查：**FAIL**。

## 构建与产品

- `/home/mte/FOLD/GitProject/vsgraysimulation/build/no-vsg-product`：VSG=OFF；旧目标=[]；旧编译路径记录=0；未完成/过期对象=100。
  检查缺口：product_binary_missing: vsgraysim_control; product_binary_missing: vsgraysim_scene_designer; product_binary_missing: vsgraysim_sim_control; product_binary_missing: vsgraysim_sim_service; product_binary_missing: vsgraysim_web_view; product_build_not_up_to_date_or_failed_dry_run

## 文件、消费者与迁移要求

| 文件 | 证据分类 | 目标/产品 | 替代与验收 |
|---|---|---|---|
| `app/voxel_workshop/main.cpp` | other_configured_target | vsgraysim_voxel_workshop<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `app/web_view/ModelLaboratory.h` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `app/web_view/ModelObservation.h` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `app/web_view/ModelSensorPreview.cpp` | product_reachable | vsgraysim_web_view<br>vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `app/web_view/ModelSensorPreview.h` | no_build_evidence_not_proven_unused | <br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `app/web_view/NativeModelStudio.cpp` | product_reachable | vsgraysim_web_view<br>vsgraysim_sim_service, vsgraysim_web_view | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `app/web_view/main.cpp` | product_reachable | vsgraysim_web_view<br>vsgraysim_sim_service, vsgraysim_web_view | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `gui/SceneDesignerWindow.cpp` | product_reachable | vsgraysim_gui_lib<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/SimulationControlWindow.cpp` | product_reachable | vsgraysim_gui_lib<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/display/EarthPanel.cpp` | product_reachable | vsgraysim_gui_lib<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/display/EarthPanel.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/display/RadarTerrainMap.cpp` | product_reachable | vsgraysim_gui_lib<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/display/RadarTerrainMap.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/AircraftCockpitFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/AircraftCockpitFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/AircraftExterior.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/AircraftExterior.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/AnalysisOverlayFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/AnalysisOverlayFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/AviationParticles.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/AviationParticles.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/BrushEditFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/BrushEditFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/CockpitInterior.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/CockpitInterior.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/CockpitPhotoPanel.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/CockpitPhotoPanel.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/CockpitSpatial.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/CockpitSpatial.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/CommonFeatures.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/CommonFeatures.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/DetectionEffectFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/DetectionEffectFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/EarthViewFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/EarthViewFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/EngagementVisualFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/EngagementVisualFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/EnvFeatures.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/EnvFeatures.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/EnvLabWindow.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/EnvironmentLightingFrame.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/FlightTrailCurve.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/GeoTerrainExporter.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/OcclusionQueryService.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/OcclusionQueryService.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/PlatformAnimationEffects.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/PlatformAnimationEffects.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/PlatformMotionFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/PlatformMotionFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/PlaybackFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/PlaybackFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/ReferenceGridFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/ReferenceGridFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/RelationshipVisualFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/RelationshipVisualFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/ScenarioPreviewFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/ScenarioPreviewFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/SceneAudioFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/SceneDesignFacade.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/SceneDesignFacade.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/SceneEffectsAdapter.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/SceneEffectsAdapter.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/SceneSpectralOutput.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/SensorFovFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `gui/viewport3d/SensorFovFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `gui/viewport3d/SimulationDisplayFacade.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/SimulationDisplayFacade.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/TerrainLayerFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/TerrainLayerFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/TrailFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/TrailFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/TrajectoryFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/TrajectoryFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/Viewport3DView.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/Viewport3DView.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/ViewportContext.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/ViewportContext.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/ViewportKit.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/ViewportKit.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/ViewportTypes.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/VoxelSceneFeature.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/VoxelSceneFeature.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/VsgQtWidget.cpp` | product_reachable | vsgraysim_viewport3d<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/viewport3d/VsgQtWidget.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/voxel/SceneAuthoringPanel.cpp` | product_reachable | vsgraysim_gui_lib<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/voxel/SharedSceneWorkspace.cpp` | product_reachable | vsgraysim_gui_lib<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/voxel/SmartDeploymentPanel.cpp` | product_reachable | vsgraysim_gui_lib<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `gui/voxel/SmartDeploymentPanel.h` | no_build_evidence_not_proven_unused | <br> | 原生视口、相机/拾取/对象命令；验收操作、动画与状态回报 |
| `include/vsgraysim/Simulation.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/core/DisplayAsset.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/core/ObjLoader.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/EmissionEncoding.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/EnvironmentTerrain.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/LocalIrradiance.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/LocalLightingSurfaceBinding.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/LocalReflection.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/OrbitalGlobe.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/SurfaceClusters.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/SurfaceMesh.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/TerrainCloudShadow.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/TerrainDisplay.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/TransparentSurfaceBinding.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/VoxelEquipmentRuntime.h` | public_header | <br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `include/vsgraysim/earth/VoxelOceanDisplay.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/earth/VoxelSceneDisplay.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/layer1_scene/DynamicMultiSpectralNode.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/layer1_scene/MultiSpectralGeometryNode.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/layer1_scene/SceneBuilder.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/layer1_scene/TerrainSystem.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/layer2_rt/RayTracer.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/layer5_vis/SimulationViewport.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/layer5_vis/Visualizer.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/DevicePageBudget.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/LocalLightingAttachments.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/LocalLightingBudget.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/LocalLightingResidency.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/PreviewUiCommand.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/SceneFrameExecutor.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/SceneGpuPages.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/StreamedScenePages.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/VoxelOpaqueDraw.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/VoxelSceneResources.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/VulkanGeometryPagePool.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/VulkanSceneRenderer.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/render/VulkanTexturePagePool.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/scene_adapter/GeoFrame.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/scene_adapter/GeoNavigation.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/scene_adapter/Orientation.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/scene_adapter/SceneMathBridge.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `include/vsgraysim/scene_adapter/WorldState.h` | public_header | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `lib/objloader/ObjLoader.cpp` | no_build_evidence_not_proven_unused | <br> | 移至离线转换或原生导入；验收单位、部件、材质及挂点 |
| `lib/rendering/LocalLightingAttachments.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/LocalLightingBudget.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/LocalLightingResidency.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/MaterialMipImages.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/MaterialMipImages.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/MaterialTextureBinding.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/MaterialTextureBinding.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/SceneFrameExecutor.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/SceneGpuPages.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/SceneHdr.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/SceneHdr.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/ShadowAttachments.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/ShadowAttachments.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/StreamedScenePages.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/TerrainDisplayPages.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/TerrainDisplayPages.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/VoxelOpaquePass.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/VoxelOpaquePass.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/VoxelSceneResources.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/VsgFrameRecording.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/VsgFrameRecording.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/VulkanGeometryPagePool.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/VulkanSceneRenderer.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/rendering/VulkanTexturePagePool.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/EarthShader.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/EnvironmentTerrain.cpp` | product_reachable | vsgraysim_voxel_earth<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/LocalIrradiance.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/LocalLightingSurfaceBinding.cpp` | product_reachable | vsgraysim_voxel_earth<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/LocalReflection.cpp` | product_reachable | vsgraysim_rendering<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/LocalSurfaceQuery.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/OrbitalGlobe.cpp` | product_reachable | vsgraysim_earth_globe<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/SurfaceClusters.cpp` | product_reachable | vsgraysim_voxel_earth<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/TerrainCloudShadow.cpp` | product_reachable | vsgraysim_voxel_earth<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/TransparentSurfaceBinding.cpp` | product_reachable | vsgraysim_voxel_earth<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/VoxelOceanDisplay.cpp` | product_reachable | vsgraysim_voxel_earth<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/VsgGraphicsPipelineBinding.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/VsgRenderScope.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/src/VsgVoxelDraw.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_earth/tests/native_scene.cpp` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `lib/voxel_ui/PreviewUiCommand.cpp` | product_reachable | vsgraysim_preview_ui<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `src/Simulation.cpp` | product_reachable | vsgraysim_runtime<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `src/earth/LegacyModelInput.cpp` | no_build_evidence_not_proven_unused | <br> | 移至离线转换或原生导入；验收单位、部件、材质及挂点 |
| `src/earth/LegacyModelInput.h` | no_build_evidence_not_proven_unused | <br> | 移至离线转换或原生导入；验收单位、部件、材质及挂点 |
| `src/earth/SurfaceMesh.cpp` | product_reachable | vsgraysim_voxel_earth<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `src/earth/VoxelEquipmentEnvironment.h` | no_build_evidence_not_proven_unused | <br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `src/earth/VoxelEquipmentRuntime.cpp` | product_reachable | vsgraysim_runtime<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `src/earth/VoxelSceneDisplay.cpp` | product_reachable | vsgraysim_voxel_earth<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `src/earth/VoxelSceneSensors.cpp` | product_reachable | vsgraysim_voxel_earth<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `src/earth/VoxelSensorSession.cpp` | product_reachable | vsgraysim_runtime<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `src/layer1_scene/DisplayAsset.cpp` | product_reachable | vsgraysim_runtime<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `src/layer1_scene/SceneBuilder.cpp` | product_reachable | vsgraysim_runtime<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `src/layer1_scene/TerrainSystem.cpp` | product_reachable | vsgraysim_runtime<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `src/layer2_rt/RayTracer.cpp` | product_reachable | vsgraysim_runtime<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `src/layer2_rt/SimulationGpuAdapter.cpp` | product_reachable | vsgraysim_runtime<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `src/layer5_vis/Visualizer.cpp` | other_configured_target | vsgraysim_core<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `env_modules/include/rocky_env/AtmosphereRender.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/BandRT.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/DynamicScene.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/EnvApi.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/EnvPhysicsService.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/GBufferPool.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/GimbalModel.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/GpuContext.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/GpuSensorRuntime.h` | no_build_evidence_not_proven_unused | <br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/include/rocky_env/GpuVoxelCloud.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/RadarChain.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/RockyGraphicsFeatures.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/SceneSource.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/SensorInstance.h` | no_build_evidence_not_proven_unused | <br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/include/rocky_env/SensorPipeline.h` | no_build_evidence_not_proven_unused | <br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/include/rocky_env/SensorRecorderBridge.h` | no_build_evidence_not_proven_unused | <br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/include/rocky_env/SharedSceneResources.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/SparseCloudVolume.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/SwapchainReadback.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/VoxelCloudCluster.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/include/rocky_env/VoxelWeather.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/AtmosphereLUT.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/AtmosphereLUT.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/AtmospherePhysics.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/AtmospherePhysics.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/CloudLightCache.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/CloudLightCache.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/CloudLightField.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/CloudLightField.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/CloudModule.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/CloudSurfaceShadow.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/CloudSurfaceShadow.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/CloudTemporal.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/CloudTemporal.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/EnvCommon.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/EnvCommon.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/EnvStack.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/EphemerisBridge.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/EphemerisBridge.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/GpuVoxelCloud.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/MoonTexture.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/MoonTexture.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/NativeComputeGrid.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/NativeComputeGrid.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/OceanFFTField.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/OceanFFTField.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/OceanModule.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/Precipitation.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/Precipitation.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/SkyModule.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/SkyTypes.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/SparseCloudVolume.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/StarTexture.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/StarTexture.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/VoxelCloudCluster.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/VoxelWeather.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/WeatherHistory.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/WeatherReflection.cpp` | product_reachable | vsgraysim_earth_environment<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/WeatherReflection.h` | no_build_evidence_not_proven_unused | <br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/src/sensor/BandRT.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/EnvPhysicsService.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/GBufferPool.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/GimbalModel.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/GpuContext.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/GpuSensorRuntime.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/RadarChain.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/SceneSource.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/SensorBindings.h` | no_build_evidence_not_proven_unused | <br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/SensorComputeCommand.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/SensorComputeCommand.h` | no_build_evidence_not_proven_unused | <br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/SensorInstance.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/SensorPipeline.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/SensorRayScene.h` | no_build_evidence_not_proven_unused | <br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/SensorRecorderBridge.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/SensorShaderCache.h` | no_build_evidence_not_proven_unused | <br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/src/sensor/SharedSceneResources.cpp` | product_reachable | vsgraysim_rocky_env<br>vsgraysim_control, vsgraysim_scene_designer, vsgraysim_sim_control, vsgraysim_sim_service, vsgraysim_web_view | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `env_modules/tests/smoke_cloud.cpp` | other_configured_target | env_smoke_cloud<br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/tests/smoke_ocean.cpp` | other_configured_target | env_smoke_ocean<br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/tests/smoke_sky.cpp` | other_configured_target | env_smoke_sky<br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `env_modules/tools/cloud_viewpoints.cpp` | other_configured_target | cloud_viewpoints<br> | 原生场景数据、资源与帧调度；保留效果算法并做同机位回归 |
| `tests/aircraft_cockpit_tests.cpp` | other_configured_target | sim_aircraft_cockpit_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/assimp_voxel_import_tests.cpp` | other_configured_target | sim_assimp_voxel_import_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/cloud_edge_gpu_checks.h` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/cloud_light_cache_gpu_checks.h` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/cloud_light_field_gpu_checks.h` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/cloud_temporal_gpu_tests.cpp` | other_configured_target | sim_cloud_temporal_gpu_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/cockpit_exterior_capture.cpp` | other_configured_target | sim_aircraft_cockpit_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_ah64_rotor_capture.cpp` | other_configured_target | sim_earth_gui_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_aircraft_debris_capture.cpp` | other_configured_target | sim_earth_gui_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_atmosphere_tests.cpp` | other_configured_target | sim_earth_atmosphere_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_aviation_capture.cpp` | other_configured_target | sim_earth_gui_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_detail_capture.cpp` | other_configured_target | sim_earth_gui_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_environment_tests.cpp` | other_configured_target | sim_earth_environment_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_gui_tests.cpp` | other_configured_target | sim_earth_gui_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_naval_pass.h` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_ocean_capture.cpp` | other_configured_target | sim_earth_gui_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_ocean_weather_pass.h` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_platform_motion_capture.cpp` | other_configured_target | sim_earth_gui_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_surface_tests.cpp` | other_configured_target | sim_earth_surface_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_topic_pass.h` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_unified_capture.cpp` | other_configured_target | sim_earth_gui_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/earth_voxel_model_tests.cpp` | other_configured_target | sim_earth_voxel_model_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/gpu_runtime_tests.cpp` | other_configured_target | sim_gpu_runtime_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/ground_weather_gpu_checks.h` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/material_mip_images_tests.cpp` | other_configured_target | sim_material_mips_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/ocean_specular_gpu_checks.h` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/scene_package_tests.cpp` | other_configured_target | sim_scene_package_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/terrain_stream_benchmark.h` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/usd_voxel_import_tests.cpp` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/voxel_asset_import_tests.cpp` | no_build_evidence_not_proven_unused | <br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/voxel_earth_scene_tests.cpp` | other_configured_target | sim_voxel_earth_scene_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/voxel_earth_sensor_tests.cpp` | other_configured_target | sim_voxel_earth_sensor_tests<br> | 原生设备/资源句柄、批调度与读回；验收多波段/雷达测量一致性 |
| `tests/voxel_equipment_tests.cpp` | other_configured_target | sim_voxel_equipment_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/voxel_fracture_tests.cpp` | other_configured_target | sim_voxel_fracture_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/voxel_ocean_gpu_tests.cpp` | other_configured_target | sim_voxel_ocean_gpu_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/voxel_project_link_tests.cpp` | other_configured_target | sim_voxel_project_link_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/voxel_scene_tests.cpp` | other_configured_target | sim_voxel_scene_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |
| `tests/world_tests.cpp` | other_configured_target | sim_world_tests<br> | 引擎自有数学/场景接口；保持体素、物理及场景发布语义 |

## 严格检查未满足项

- binary_evidence_incomplete: vsgraysim_control
- binary_evidence_incomplete: vsgraysim_deployment_adapter
- binary_evidence_incomplete: vsgraysim_earth_environment
- binary_evidence_incomplete: vsgraysim_earth_globe
- binary_evidence_incomplete: vsgraysim_earth_shaders
- binary_evidence_incomplete: vsgraysim_engine_worker
- binary_evidence_incomplete: vsgraysim_gui_lib
- binary_evidence_incomplete: vsgraysim_preview_ui
- binary_evidence_incomplete: vsgraysim_rendering
- binary_evidence_incomplete: vsgraysim_rocky_env
- binary_evidence_incomplete: vsgraysim_runtime
- binary_evidence_incomplete: vsgraysim_scene_designer
- binary_evidence_incomplete: vsgraysim_sim_control
- binary_evidence_incomplete: vsgraysim_sim_service
- binary_evidence_incomplete: vsgraysim_voxel_earth
- binary_evidence_incomplete: vsgraysim_web_view
- legacy_code_in_product_or_public_API
- legacy_production_source_outside_archive_including_inactive_code
- missing_or_stale_objects
- product_binary_missing: vsgraysim_control
- product_binary_missing: vsgraysim_scene_designer
- product_binary_missing: vsgraysim_sim_control
- product_binary_missing: vsgraysim_sim_service
- product_binary_missing: vsgraysim_web_view
- product_build_not_up_to_date_or_failed_dry_run

本工具检查依赖退出，不替代场景画质、多波段、物理、交互或性能验收。CMake 生成的编译图与源码可能正被其他工作更新；发现未完成构建时不能给出发布通过结论。
