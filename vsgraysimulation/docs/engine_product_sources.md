# 四个正式程序的编译单元索引

[返回架构总览](engine_architecture.md) · [生成脚本](../tools/migration/native_product_map.py)

本表取自 `no-vsg-product` 配置的 Ninja 命令图与编译数据库。按构建目标和使用方分组，展开可定位源文件。
只列仓库内有独立编译命令的源文件，排除第三方、生成文件、头文件、着色器和运行时动态资源。
勾选表示该程序的构建依赖可达该编译单元。静态链接时可能裁掉未用符号，动态加载的功能也需单独验证。

共 76 个构建目标，338 个不同源文件。

| 构建目标 | 单元 | 设计 | 主控 | 显控 | 服务 |
|---|---:|:---:|:---:|:---:|:---:|
| [`scene_deployment`](#unit-1) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`voxel_scene`](#unit-2) | 1 | ✓ | · | · | ✓ |
| [`vsgraysim_acoustics`](#unit-3) | 2 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_algo`](#unit-4) | 2 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_asset_pages`](#unit-5) | 2 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_asset_runtime`](#unit-6) | 3 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_asset_stream`](#unit-7) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_broker`](#unit-8) | 6 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_clock`](#unit-9) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_cloud_publication`](#unit-10) | 1 | · | ✓ | · | ✓ |
| [`vsgraysim_control`](#unit-11) | 2 | · | · | ✓ | · |
| [`vsgraysim_cuda`](#unit-12) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_deployment_adapter`](#unit-13) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_earth_tiles`](#unit-14) | 2 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_editable_terrain`](#unit-15) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_engine_sdk`](#unit-16) | 3 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_engine_video`](#unit-17) | 1 | · | · | · | ✓ |
| [`vsgraysim_engine_view`](#unit-18) | 2 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_engine_worker`](#unit-19) | 3 | · | ✓ | · | ✓ |
| [`vsgraysim_geo_export`](#unit-20) | 1 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_gui_lib`](#unit-21) | 47 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_imgui`](#unit-22) | 1 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_ipc`](#unit-23) | 6 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_model_bake`](#unit-24) | 3 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_native_cloud_solver`](#unit-25) | 1 | · | ✓ | · | ✓ |
| [`vsgraysim_native_model_studio`](#unit-26) | 1 | · | · | · | ✓ |
| [`vsgraysim_native_publication`](#unit-27) | 6 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_native_receiver`](#unit-28) | 5 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_nature_runtime`](#unit-29) | 5 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_obj_mesh`](#unit-30) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_physics`](#unit-31) | 5 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_platform`](#unit-32) | 9 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_platform_animation`](#unit-33) | 5 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_process_runtime`](#unit-34) | 3 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_project`](#unit-35) | 9 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_qt_earth_execution`](#unit-36) | 1 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_qt_imgui`](#unit-37) | 1 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_qt_spectral`](#unit-38) | 1 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_qt_surface`](#unit-39) | 1 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_qt_voxel_output`](#unit-40) | 1 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_radio_products`](#unit-41) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_radio_propagation`](#unit-42) | 34 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_radio_scene`](#unit-43) | 2 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_ray_dispatch`](#unit-44) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_render_graph`](#unit-45) | 4 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_resource_scheduler`](#unit-46) | 1 | · | · | · | ✓ |
| [`vsgraysim_runtime`](#unit-47) | 22 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_scene_designer`](#unit-48) | 1 | ✓ | · | · | · |
| [`vsgraysim_scene_runtime`](#unit-49) | 8 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_sensor_model`](#unit-50) | 5 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_sensor_scene`](#unit-51) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_sensor_vulkan`](#unit-52) | 5 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_sim_control`](#unit-53) | 1 | · | ✓ | · | · |
| [`vsgraysim_sim_service`](#unit-54) | 4 | · | · | · | ✓ |
| [`vsgraysim_simulation_scene`](#unit-55) | 3 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_solid_compiler`](#unit-56) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_spectral_sky`](#unit-57) | 5 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_telemetry`](#unit-58) | 1 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_terrain_debris`](#unit-59) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_terrain_runtime`](#unit-60) | 2 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_terrain_stream`](#unit-61) | 3 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_usd_bridge`](#unit-62) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_vegetation_runtime`](#unit-63) | 6 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_view_environment`](#unit-64) | 2 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_viewport3d`](#unit-65) | 15 | ✓ | ✓ | ✓ | · |
| [`vsgraysim_voxel`](#unit-66) | 3 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_voxel_domain`](#unit-67) | 17 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_voxel_query`](#unit-68) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_voxel_vulkan`](#unit-69) | 15 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_vulkan_backend`](#unit-70) | 12 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_water_runtime`](#unit-71) | 2 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_web_view`](#unit-72) | 2 | · | · | · | ✓ |
| [`vsgraysim_world_physics`](#unit-73) | 3 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_world_raster`](#unit-74) | 2 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_world_runtime`](#unit-75) | 1 | ✓ | ✓ | ✓ | ✓ |
| [`vsgraysim_world_usd`](#unit-76) | 1 | ✓ | ✓ | ✓ | ✓ |

## 源文件

<a id="unit-1"></a>

<details>
<summary>scene_deployment · 设计、主控、显控、服务 · 1</summary>

- [`lib/scene_authoring/Deployment.cpp`](../lib/scene_authoring/Deployment.cpp)

</details>

<a id="unit-2"></a>

<details>
<summary>voxel_scene · 设计、服务 · 1</summary>

- [`tools/voxel_scene.cpp`](../tools/voxel_scene.cpp)

</details>

<a id="unit-3"></a>

<details>
<summary>vsgraysim_acoustics · 设计、主控、显控、服务 · 2</summary>

- [`src/earth/DepthSounder.cpp`](../src/earth/DepthSounder.cpp)
- [`src/earth/SceneAcoustics.cpp`](../src/earth/SceneAcoustics.cpp)

</details>

<a id="unit-4"></a>

<details>
<summary>vsgraysim_algo · 设计、主控、显控 · 2</summary>

- [`lib/algo/factory/AlgoConfig.cpp`](../lib/algo/factory/AlgoConfig.cpp)
- [`lib/algo/factory/AlgoFactory.cpp`](../lib/algo/factory/AlgoFactory.cpp)

</details>

<a id="unit-5"></a>

<details>
<summary>vsgraysim_asset_pages · 设计、主控、显控、服务 · 2</summary>

- [`lib/voxel_assets/NativeAssetPages.cpp`](../lib/voxel_assets/NativeAssetPages.cpp)
- [`lib/voxel_assets/NativeSolidAsset.cpp`](../lib/voxel_assets/NativeSolidAsset.cpp)

</details>

<a id="unit-6"></a>

<details>
<summary>vsgraysim_asset_runtime · 设计、主控、显控、服务 · 3</summary>

- [`lib/asset_runtime/src/Cache.cpp`](../lib/asset_runtime/src/Cache.cpp)
- [`lib/asset_runtime/src/File.cpp`](../lib/asset_runtime/src/File.cpp)
- [`lib/asset_runtime/src/WorldAssets.cpp`](../lib/asset_runtime/src/WorldAssets.cpp)

</details>

<a id="unit-7"></a>

<details>
<summary>vsgraysim_asset_stream · 设计、主控、显控、服务 · 1</summary>

- [`lib/voxel_assets/AssetStream.cpp`](../lib/voxel_assets/AssetStream.cpp)

</details>

<a id="unit-8"></a>

<details>
<summary>vsgraysim_broker · 设计、主控、显控、服务 · 6</summary>

- [`src/broker/BrokerNet.cpp`](../src/broker/BrokerNet.cpp)
- [`src/broker/EquipmentRegistry.cpp`](../src/broker/EquipmentRegistry.cpp)
- [`src/broker/FrameRecorder.cpp`](../src/broker/FrameRecorder.cpp)
- [`src/broker/GpuBuffer.cpp`](../src/broker/GpuBuffer.cpp)
- [`src/broker/RadarFrameCodec.cpp`](../src/broker/RadarFrameCodec.cpp)
- [`src/broker/SimDataBroker.cpp`](../src/broker/SimDataBroker.cpp)

</details>

<a id="unit-9"></a>

<details>
<summary>vsgraysim_clock · 设计、主控、显控、服务 · 1</summary>

- [`src/kernel/TimingBus.cpp`](../src/kernel/TimingBus.cpp)

</details>

<a id="unit-10"></a>

<details>
<summary>vsgraysim_cloud_publication · 主控、服务 · 1</summary>

- [`service/LocalCloudField.cpp`](../service/LocalCloudField.cpp)

</details>

<a id="unit-11"></a>

<details>
<summary>vsgraysim_control · 显控 · 2</summary>

- [`app/control/ServiceConnection.cpp`](../app/control/ServiceConnection.cpp)
- [`app/control/main.cpp`](../app/control/main.cpp)

</details>

<a id="unit-12"></a>

<details>
<summary>vsgraysim_cuda · 设计、主控、显控、服务 · 1</summary>

- [`cuda/signal_processing.cu`](../cuda/signal_processing.cu)

</details>

<a id="unit-13"></a>

<details>
<summary>vsgraysim_deployment_adapter · 设计、主控、显控、服务 · 1</summary>

- [`lib/scene_authoring/VoxelDeploymentAdapter.cpp`](../lib/scene_authoring/VoxelDeploymentAdapter.cpp)

</details>

<a id="unit-14"></a>

<details>
<summary>vsgraysim_earth_tiles · 设计、主控、显控、服务 · 2</summary>

- [`src/earth/EarthSourcePaths.cpp`](../src/earth/EarthSourcePaths.cpp)
- [`src/earth/NativeEarthTileSource.cpp`](../src/earth/NativeEarthTileSource.cpp)

</details>

<a id="unit-15"></a>

<details>
<summary>vsgraysim_editable_terrain · 设计、主控、显控、服务 · 1</summary>

- [`src/layer1_scene/TerrainSystem.cpp`](../src/layer1_scene/TerrainSystem.cpp)

</details>

<a id="unit-16"></a>

<details>
<summary>vsgraysim_engine_sdk · 设计、主控、显控、服务 · 3</summary>

- [`lib/engine/Equipment.cpp`](../lib/engine/Equipment.cpp)
- [`lib/engine/Runtime.cpp`](../lib/engine/Runtime.cpp)
- [`lib/engine/World.cpp`](../lib/engine/World.cpp)

</details>

<a id="unit-17"></a>

<details>
<summary>vsgraysim_engine_video · 服务 · 1</summary>

- [`lib/engine/NvencAvc.cpp`](../lib/engine/NvencAvc.cpp)

</details>

<a id="unit-18"></a>

<details>
<summary>vsgraysim_engine_view · 设计、主控、显控、服务 · 2</summary>

- [`lib/engine/OffscreenQueue.cpp`](../lib/engine/OffscreenQueue.cpp)
- [`lib/engine/ViewService.cpp`](../lib/engine/ViewService.cpp)

</details>

<a id="unit-19"></a>

<details>
<summary>vsgraysim_engine_worker · 主控、服务 · 3</summary>

- [`service/BrowserEarthSurface.cpp`](../service/BrowserEarthSurface.cpp)
- [`service/ServiceProducts.cpp`](../service/ServiceProducts.cpp)
- [`service/SimulationEngineWorker.cpp`](../service/SimulationEngineWorker.cpp)

</details>

<a id="unit-20"></a>

<details>
<summary>vsgraysim_geo_export · 设计、主控、显控 · 1</summary>

- [`lib/adapters/raster/GeoTerrainExporter.cpp`](../lib/adapters/raster/GeoTerrainExporter.cpp)

</details>

<a id="unit-21"></a>

<details>
<summary>vsgraysim_gui_lib · 设计、主控、显控 · 47</summary>

- [`gui/AssetBrowserWidget.cpp`](../gui/AssetBrowserWidget.cpp)
- [`gui/CfarProcessor.cpp`](../gui/CfarProcessor.cpp)
- [`gui/EquipmentLinkDialog.cpp`](../gui/EquipmentLinkDialog.cpp)
- [`gui/MtiMtdProcessor.cpp`](../gui/MtiMtdProcessor.cpp)
- [`gui/PpiDisplay.cpp`](../gui/PpiDisplay.cpp)
- [`gui/PreviewRenderer.cpp`](../gui/PreviewRenderer.cpp)
- [`gui/SceneDesignerWindow.cpp`](../gui/SceneDesignerWindow.cpp)
- [`gui/SceneStartDialog.cpp`](../gui/SceneStartDialog.cpp)
- [`gui/SceneValidator.cpp`](../gui/SceneValidator.cpp)
- [`gui/ScrollableImageView.cpp`](../gui/ScrollableImageView.cpp)
- [`gui/SimMonitorPanels.cpp`](../gui/SimMonitorPanels.cpp)
- [`gui/SimStartDialog.cpp`](../gui/SimStartDialog.cpp)
- [`gui/SimulationControlWindow.cpp`](../gui/SimulationControlWindow.cpp)
- [`gui/SimulationServicePanel.cpp`](../gui/SimulationServicePanel.cpp)
- [`gui/SimulationWorkerClient.cpp`](../gui/SimulationWorkerClient.cpp)
- [`gui/TerrainAnalyzer.cpp`](../gui/TerrainAnalyzer.cpp)
- [`gui/TrackManager.cpp`](../gui/TrackManager.cpp)
- [`gui/base/BaseWindow.cpp`](../gui/base/BaseWindow.cpp)
- [`gui/base/DesktopApplication.cpp`](../gui/base/DesktopApplication.cpp)
- [`gui/base/DockBuilder.cpp`](../gui/base/DockBuilder.cpp)
- [`gui/base/PropertyTreeWidget.cpp`](../gui/base/PropertyTreeWidget.cpp)
- [`gui/base/ThemeManager.cpp`](../gui/base/ThemeManager.cpp)
- [`gui/base/WidgetFactory.cpp`](../gui/base/WidgetFactory.cpp)
- [`gui/display/AircraftCockpitPanel.cpp`](../gui/display/AircraftCockpitPanel.cpp)
- [`gui/display/CockpitControlSignals.cpp`](../gui/display/CockpitControlSignals.cpp)
- [`gui/display/CockpitProfile.cpp`](../gui/display/CockpitProfile.cpp)
- [`gui/display/ConsoleSelector.cpp`](../gui/display/ConsoleSelector.cpp)
- [`gui/display/ControlWorkbench.cpp`](../gui/display/ControlWorkbench.cpp)
- [`gui/display/EarthPanel.cpp`](../gui/display/EarthPanel.cpp)
- [`gui/display/EquipmentSession.cpp`](../gui/display/EquipmentSession.cpp)
- [`gui/display/EquipmentViewProcesses.cpp`](../gui/display/EquipmentViewProcesses.cpp)
- [`gui/display/FlightPanel.cpp`](../gui/display/FlightPanel.cpp)
- [`gui/display/JoystickInput.cpp`](../gui/display/JoystickInput.cpp)
- [`gui/display/PanelProcessing.cpp`](../gui/display/PanelProcessing.cpp)
- [`gui/display/PlatformInstruments.cpp`](../gui/display/PlatformInstruments.cpp)
- [`gui/display/RadarTerrainMap.cpp`](../gui/display/RadarTerrainMap.cpp)
- [`gui/display/RelationshipGraphView.cpp`](../gui/display/RelationshipGraphView.cpp)
- [`gui/display/SensorPanels.cpp`](../gui/display/SensorPanels.cpp)
- [`gui/display/SonarDisplayPanel.cpp`](../gui/display/SonarDisplayPanel.cpp)
- [`gui/display/VoxelEquipmentWorkbench.cpp`](../gui/display/VoxelEquipmentWorkbench.cpp)
- [`gui/display/WorkMode.cpp`](../gui/display/WorkMode.cpp)
- [`gui/display/WorkspaceProfile.cpp`](../gui/display/WorkspaceProfile.cpp)
- [`gui/testing/FormalChainValidation.cpp`](../gui/testing/FormalChainValidation.cpp)
- [`gui/voxel/ModelLibraryDialog.cpp`](../gui/voxel/ModelLibraryDialog.cpp)
- [`gui/voxel/SceneAuthoringPanel.cpp`](../gui/voxel/SceneAuthoringPanel.cpp)
- [`gui/voxel/SharedSceneWorkspace.cpp`](../gui/voxel/SharedSceneWorkspace.cpp)
- [`gui/voxel/SmartDeploymentPanel.cpp`](../gui/voxel/SmartDeploymentPanel.cpp)

</details>

<a id="unit-22"></a>

<details>
<summary>vsgraysim_imgui · 设计、主控、显控 · 1</summary>

- [`lib/voxel_ui/VulkanUiPass.cpp`](../lib/voxel_ui/VulkanUiPass.cpp)

</details>

<a id="unit-23"></a>

<details>
<summary>vsgraysim_ipc · 设计、主控、显控、服务 · 6</summary>

- [`lib/ipc/ControlChannel.cpp`](../lib/ipc/ControlChannel.cpp)
- [`lib/ipc/DataChannel.cpp`](../lib/ipc/DataChannel.cpp)
- [`lib/ipc/InProcessTransport.cpp`](../lib/ipc/InProcessTransport.cpp)
- [`lib/ipc/ServiceDiscovery.cpp`](../lib/ipc/ServiceDiscovery.cpp)
- [`lib/ipc/ShmTransport.cpp`](../lib/ipc/ShmTransport.cpp)
- [`lib/ipc/TelemetryChannel.cpp`](../lib/ipc/TelemetryChannel.cpp)

</details>

<a id="unit-24"></a>

<details>
<summary>vsgraysim_model_bake · 设计、主控、显控、服务 · 3</summary>

- [`src/earth/NativeModelBake.cpp`](../src/earth/NativeModelBake.cpp)
- [`src/earth/NativeModelSource.cpp`](../src/earth/NativeModelSource.cpp)
- [`src/earth/VoxelDisplayGlassMap.cpp`](../src/earth/VoxelDisplayGlassMap.cpp)

</details>

<a id="unit-25"></a>

<details>
<summary>vsgraysim_native_cloud_solver · 主控、服务 · 1</summary>

- [`lib/rendering/NativeCloudSolver.cpp`](../lib/rendering/NativeCloudSolver.cpp)

</details>

<a id="unit-26"></a>

<details>
<summary>vsgraysim_native_model_studio · 服务 · 1</summary>

- [`app/web_view/NativeModelStudio.cpp`](../app/web_view/NativeModelStudio.cpp)

</details>

<a id="unit-27"></a>

<details>
<summary>vsgraysim_native_publication · 设计、主控、显控、服务 · 6</summary>

- [`lib/scene_publication/NativeEarthViewSession.cpp`](../lib/scene_publication/NativeEarthViewSession.cpp)
- [`lib/scene_publication/NativeModelPublication.cpp`](../lib/scene_publication/NativeModelPublication.cpp)
- [`lib/scene_publication/NativeRadioOverlay.cpp`](../lib/scene_publication/NativeRadioOverlay.cpp)
- [`lib/scene_publication/NativeSolidPublication.cpp`](../lib/scene_publication/NativeSolidPublication.cpp)
- [`lib/scene_publication/NativeVoxelPublication.cpp`](../lib/scene_publication/NativeVoxelPublication.cpp)
- [`lib/scene_publication/WorldSurfaceBinding.cpp`](../lib/scene_publication/WorldSurfaceBinding.cpp)

</details>

<a id="unit-28"></a>

<details>
<summary>vsgraysim_native_receiver · 设计、主控、显控、服务 · 5</summary>

- [`env_modules/src/sensor/GpuSensorRuntime.cpp`](../env_modules/src/sensor/GpuSensorRuntime.cpp)
- [`env_modules/src/sensor/NativeCamera.cpp`](../env_modules/src/sensor/NativeCamera.cpp)
- [`env_modules/src/sensor/NativeRadar.cpp`](../env_modules/src/sensor/NativeRadar.cpp)
- [`env_modules/src/sensor/NativeReceiver.cpp`](../env_modules/src/sensor/NativeReceiver.cpp)
- [`env_modules/src/sensor/NativeSensorPreview.cpp`](../env_modules/src/sensor/NativeSensorPreview.cpp)

</details>

<a id="unit-29"></a>

<details>
<summary>vsgraysim_nature_runtime · 设计、主控、显控、服务 · 5</summary>

- [`lib/nature_runtime/AtmosphereRuntime.cpp`](../lib/nature_runtime/AtmosphereRuntime.cpp)
- [`lib/nature_runtime/CloudRuntime.cpp`](../lib/nature_runtime/CloudRuntime.cpp)
- [`lib/nature_runtime/EnvironmentLighting.cpp`](../lib/nature_runtime/EnvironmentLighting.cpp)
- [`lib/nature_runtime/SurfaceSystems.cpp`](../lib/nature_runtime/SurfaceSystems.cpp)
- [`lib/nature_runtime/VolumetricMediumRuntime.cpp`](../lib/nature_runtime/VolumetricMediumRuntime.cpp)

</details>

<a id="unit-30"></a>

<details>
<summary>vsgraysim_obj_mesh · 设计、主控、显控、服务 · 1</summary>

- [`lib/objloader/ObjMesh.cpp`](../lib/objloader/ObjMesh.cpp)

</details>

<a id="unit-31"></a>

<details>
<summary>vsgraysim_physics · 设计、主控、显控、服务 · 5</summary>

- [`lib/platform/PlatformPhysicsBridge.cpp`](../lib/platform/PlatformPhysicsBridge.cpp)
- [`src/layer0_phys/AtmosphereModel.cpp`](../src/layer0_phys/AtmosphereModel.cpp)
- [`src/layer0_phys/CrossInductionRules.cpp`](../src/layer0_phys/CrossInductionRules.cpp)
- [`src/layer0_phys/PhysParamManager.cpp`](../src/layer0_phys/PhysParamManager.cpp)
- [`src/layer0_phys/PhysicsEngine.cpp`](../src/layer0_phys/PhysicsEngine.cpp)

</details>

<a id="unit-32"></a>

<details>
<summary>vsgraysim_platform · 设计、主控、显控 · 9</summary>

- [`lib/platform/AircraftMotion.cpp`](../lib/platform/AircraftMotion.cpp)
- [`lib/platform/GroundVehicleMotion.cpp`](../lib/platform/GroundVehicleMotion.cpp)
- [`lib/platform/MissileMotion.cpp`](../lib/platform/MissileMotion.cpp)
- [`lib/platform/NavalVesselMotion.cpp`](../lib/platform/NavalVesselMotion.cpp)
- [`lib/platform/PlatformEquipment.cpp`](../lib/platform/PlatformEquipment.cpp)
- [`lib/platform/PlatformManager.cpp`](../lib/platform/PlatformManager.cpp)
- [`lib/platform/PlatformMotionFactory.cpp`](../lib/platform/PlatformMotionFactory.cpp)
- [`lib/platform/RelationshipGraph.cpp`](../lib/platform/RelationshipGraph.cpp)
- [`lib/platform/RoutePlan.cpp`](../lib/platform/RoutePlan.cpp)

</details>

<a id="unit-33"></a>

<details>
<summary>vsgraysim_platform_animation · 设计、主控、显控 · 5</summary>

- [`gui/platform_animation/CG57Animation.cpp`](../gui/platform_animation/CG57Animation.cpp)
- [`gui/platform_animation/CockpitModel.cpp`](../gui/platform_animation/CockpitModel.cpp)
- [`gui/platform_animation/F16CAnimation.cpp`](../gui/platform_animation/F16CAnimation.cpp)
- [`gui/platform_animation/M1A2Animation.cpp`](../gui/platform_animation/M1A2Animation.cpp)
- [`gui/platform_animation/PlatformAnimation.cpp`](../gui/platform_animation/PlatformAnimation.cpp)

</details>

<a id="unit-34"></a>

<details>
<summary>vsgraysim_process_runtime · 设计、主控、显控、服务 · 3</summary>

- [`lib/process_runtime/Mailbox.cpp`](../lib/process_runtime/Mailbox.cpp)
- [`lib/process_runtime/NodeBudget.cpp`](../lib/process_runtime/NodeBudget.cpp)
- [`lib/process_runtime/Process.cpp`](../lib/process_runtime/Process.cpp)

</details>

<a id="unit-35"></a>

<details>
<summary>vsgraysim_project · 设计、主控、显控、服务 · 9</summary>

- [`src/products/SceneProduct.cpp`](../src/products/SceneProduct.cpp)
- [`src/products/TerrainProduct.cpp`](../src/products/TerrainProduct.cpp)
- [`src/project/ProjectManager.cpp`](../src/project/ProjectManager.cpp)
- [`src/project/ProjectSerializer.cpp`](../src/project/ProjectSerializer.cpp)
- [`src/project/UndoRedoSystem.cpp`](../src/project/UndoRedoSystem.cpp)
- [`src/terrain/BrushEngine.cpp`](../src/terrain/BrushEngine.cpp)
- [`src/terrain/LayerStack.cpp`](../src/terrain/LayerStack.cpp)
- [`src/terrain/TerrainSystem.cpp`](../src/terrain/TerrainSystem.cpp)
- [`src/terrain/TileStore.cpp`](../src/terrain/TileStore.cpp)

</details>

<a id="unit-36"></a>

<details>
<summary>vsgraysim_qt_earth_execution · 设计、主控、显控 · 1</summary>

- [`gui/viewport3d/QtEarthFrameExecutor.cpp`](../gui/viewport3d/QtEarthFrameExecutor.cpp)

</details>

<a id="unit-37"></a>

<details>
<summary>vsgraysim_qt_imgui · 设计、主控、显控 · 1</summary>

- [`gui/viewport3d/NativeImGuiLayer.cpp`](../gui/viewport3d/NativeImGuiLayer.cpp)

</details>

<a id="unit-38"></a>

<details>
<summary>vsgraysim_qt_spectral · 设计、主控、显控 · 1</summary>

- [`gui/viewport3d/NativeSpectralOutput.cpp`](../gui/viewport3d/NativeSpectralOutput.cpp)

</details>

<a id="unit-39"></a>

<details>
<summary>vsgraysim_qt_surface · 设计、主控、显控 · 1</summary>

- [`gui/viewport3d/QtVoxelSurface.cpp`](../gui/viewport3d/QtVoxelSurface.cpp)

</details>

<a id="unit-40"></a>

<details>
<summary>vsgraysim_qt_voxel_output · 设计、主控、显控 · 1</summary>

- [`gui/viewport3d/NativeViewportOutput.cpp`](../gui/viewport3d/NativeViewportOutput.cpp)

</details>

<a id="unit-41"></a>

<details>
<summary>vsgraysim_radio_products · 设计、主控、显控、服务 · 1</summary>

- [`lib/radio_propagation/src/Products.cpp`](../lib/radio_propagation/src/Products.cpp)

</details>

<a id="unit-42"></a>

<details>
<summary>vsgraysim_radio_propagation · 设计、主控、显控、服务 · 34</summary>

- [`lib/radio_propagation/src/Aeronautical.cpp`](../lib/radio_propagation/src/Aeronautical.cpp)
- [`lib/radio_propagation/src/Propagation.cpp`](../lib/radio_propagation/src/Propagation.cpp)
- [`lib/radio_propagation/src/Terrestrial.cpp`](../lib/radio_propagation/src/Terrestrial.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/CombineDistributions.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/CombineDistributions.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/FindKForYpiAt99Percent.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/FindKForYpiAt99Percent.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/GetPathLoss.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/GetPathLoss.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/InverseComplementaryCumulativeDistributionFunction.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/InverseComplementaryCumulativeDistributionFunction.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/LineOfSight.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/LineOfSight.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/LinearInterpolation.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/LinearInterpolation.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/LongTermVariability.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/LongTermVariability.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/NakagamiRice.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/NakagamiRice.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/P528.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/P528.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/RayOptics.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/RayOptics.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/ReflectionCoefficients.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/ReflectionCoefficients.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/SmoothEarthDiffraction.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/SmoothEarthDiffraction.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/TerminalGeometry.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/TerminalGeometry.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/TranshorizonSearch.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/TranshorizonSearch.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/Troposcatter.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/Troposcatter.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/ValidateInputs.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/ValidateInputs.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p528/data.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p528/data.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p676/GlobalWetPressure.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p676/GlobalWetPressure.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p676/LineShapeFactor.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p676/LineShapeFactor.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p676/NonresonantDebyeAttenuation.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p676/NonresonantDebyeAttenuation.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p676/OxygenData.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p676/OxygenData.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p676/RayTrace.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p676/RayTrace.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p676/RefractiveIndex.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p676/RefractiveIndex.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p676/Refractivity.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p676/Refractivity.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p676/SlantPath.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p676/SlantPath.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p676/SpecificAttenuation.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p676/SpecificAttenuation.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p676/TerrestrialPath.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p676/TerrestrialPath.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p676/WaterVapourData.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p676/WaterVapourData.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p676/WaterVapourDensityToPartialPressure.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p676/WaterVapourDensityToPartialPressure.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p835/Conversions.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p835/Conversions.cpp)
- [`lib/radio_propagation/vendor/ntia_p528/src/p835/MeanAnnualGlobalReferenceAtmosphere.cpp`](../lib/radio_propagation/vendor/ntia_p528/src/p835/MeanAnnualGlobalReferenceAtmosphere.cpp)

</details>

<a id="unit-43"></a>

<details>
<summary>vsgraysim_radio_scene · 设计、主控、显控、服务 · 2</summary>

- [`src/earth/RadioStudy.cpp`](../src/earth/RadioStudy.cpp)
- [`src/earth/RadioValidation.cpp`](../src/earth/RadioValidation.cpp)

</details>

<a id="unit-44"></a>

<details>
<summary>vsgraysim_ray_dispatch · 设计、主控、显控、服务 · 1</summary>

- [`src/layer2_rt/RayTracingPipelineWrap.cpp`](../src/layer2_rt/RayTracingPipelineWrap.cpp)

</details>

<a id="unit-45"></a>

<details>
<summary>vsgraysim_render_graph · 设计、主控、显控、服务 · 4</summary>

- [`lib/render_graph/FrameGraph.cpp`](../lib/render_graph/FrameGraph.cpp)
- [`lib/render_graph/FrameImagePlan.cpp`](../lib/render_graph/FrameImagePlan.cpp)
- [`lib/render_graph/NativeFrameGraph.cpp`](../lib/render_graph/NativeFrameGraph.cpp)
- [`lib/render_graph/VulkanFrameSubmission.cpp`](../lib/render_graph/VulkanFrameSubmission.cpp)

</details>

<a id="unit-46"></a>

<details>
<summary>vsgraysim_resource_scheduler · 服务 · 1</summary>

- [`lib/resource_scheduler/ResourceScheduler.cpp`](../lib/resource_scheduler/ResourceScheduler.cpp)

</details>

<a id="unit-47"></a>

<details>
<summary>vsgraysim_runtime · 设计、主控、显控、服务 · 22</summary>

- [`src/Simulation.cpp`](../src/Simulation.cpp)
- [`src/broker/EquipmentDataSource.cpp`](../src/broker/EquipmentDataSource.cpp)
- [`src/broker/VoxelEquipmentProcess.cpp`](../src/broker/VoxelEquipmentProcess.cpp)
- [`src/broker/VoxelEquipmentSource.cpp`](../src/broker/VoxelEquipmentSource.cpp)
- [`src/earth/ScenePresentation.cpp`](../src/earth/ScenePresentation.cpp)
- [`src/earth/VoxelEquipmentRuntime.cpp`](../src/earth/VoxelEquipmentRuntime.cpp)
- [`src/earth/VoxelSensorSession.cpp`](../src/earth/VoxelSensorSession.cpp)
- [`src/layer2_rt/AtmosphereIntegrator.cpp`](../src/layer2_rt/AtmosphereIntegrator.cpp)
- [`src/layer2_rt/CrossInductionDetector.cpp`](../src/layer2_rt/CrossInductionDetector.cpp)
- [`src/layer2_rt/RayTracer.cpp`](../src/layer2_rt/RayTracer.cpp)
- [`src/layer2_rt/SceneBVH.cpp`](../src/layer2_rt/SceneBVH.cpp)
- [`src/layer2_rt/SensorProcessor.cpp`](../src/layer2_rt/SensorProcessor.cpp)
- [`src/layer2_rt/SimulationGpuAdapter.cpp`](../src/layer2_rt/SimulationGpuAdapter.cpp)
- [`src/layer3_cuda/SignalProcessor.cpp`](../src/layer3_cuda/SignalProcessor.cpp)
- [`src/layer3b_signal/IrThermalProcessor.cpp`](../src/layer3b_signal/IrThermalProcessor.cpp)
- [`src/layer3b_signal/RadarPulseProcessor.cpp`](../src/layer3b_signal/RadarPulseProcessor.cpp)
- [`src/layer3b_signal/SarBackprojectProcessor.cpp`](../src/layer3b_signal/SarBackprojectProcessor.cpp)
- [`src/layer3b_signal/SensorSignalProcessor.cpp`](../src/layer3b_signal/SensorSignalProcessor.cpp)
- [`src/layer3b_signal/VisCameraProcessor.cpp`](../src/layer3b_signal/VisCameraProcessor.cpp)
- [`src/layer4_sched/DataDispatcher.cpp`](../src/layer4_sched/DataDispatcher.cpp)
- [`src/layer4_sched/SensorScheduler.cpp`](../src/layer4_sched/SensorScheduler.cpp)
- [`src/workspace/Workspace.cpp`](../src/workspace/Workspace.cpp)

</details>

<a id="unit-48"></a>

<details>
<summary>vsgraysim_scene_designer · 设计 · 1</summary>

- [`app/scene_designer/main.cpp`](../app/scene_designer/main.cpp)

</details>

<a id="unit-49"></a>

<details>
<summary>vsgraysim_scene_runtime · 设计、主控、显控、服务 · 8</summary>

- [`lib/scene_runtime/NativeEarth.cpp`](../lib/scene_runtime/NativeEarth.cpp)
- [`lib/scene_runtime/NativeEarthLayerQueue.cpp`](../lib/scene_runtime/NativeEarthLayerQueue.cpp)
- [`lib/scene_runtime/NativeEnvironment.cpp`](../lib/scene_runtime/NativeEnvironment.cpp)
- [`lib/scene_runtime/NativeFoliage.cpp`](../lib/scene_runtime/NativeFoliage.cpp)
- [`lib/scene_runtime/NativeVoxelLighting.cpp`](../lib/scene_runtime/NativeVoxelLighting.cpp)
- [`lib/scene_runtime/NativeVoxelScene.cpp`](../lib/scene_runtime/NativeVoxelScene.cpp)
- [`lib/scene_runtime/VegetationDraws.cpp`](../lib/scene_runtime/VegetationDraws.cpp)
- [`lib/scene_runtime/VegetationPages.cpp`](../lib/scene_runtime/VegetationPages.cpp)

</details>

<a id="unit-50"></a>

<details>
<summary>vsgraysim_sensor_model · 设计、主控、显控、服务 · 5</summary>

- [`env_modules/src/sensor/GimbalModel.cpp`](../env_modules/src/sensor/GimbalModel.cpp)
- [`env_modules/src/sensor/RadarBeam.cpp`](../env_modules/src/sensor/RadarBeam.cpp)
- [`env_modules/src/sensor/SensorInstance.cpp`](../env_modules/src/sensor/SensorInstance.cpp)
- [`env_modules/src/sensor/SensorScenario.cpp`](../env_modules/src/sensor/SensorScenario.cpp)
- [`env_modules/src/sensor/SensorScheduler.cpp`](../env_modules/src/sensor/SensorScheduler.cpp)

</details>

<a id="unit-51"></a>

<details>
<summary>vsgraysim_sensor_scene · 设计、主控、显控、服务 · 1</summary>

- [`src/earth/VoxelSceneSensors.cpp`](../src/earth/VoxelSceneSensors.cpp)

</details>

<a id="unit-52"></a>

<details>
<summary>vsgraysim_sensor_vulkan · 设计、主控、显控、服务 · 5</summary>

- [`env_modules/src/sensor/SensorAcceleration.cpp`](../env_modules/src/sensor/SensorAcceleration.cpp)
- [`env_modules/src/sensor/SensorAllocation.cpp`](../env_modules/src/sensor/SensorAllocation.cpp)
- [`env_modules/src/sensor/SensorDevice.cpp`](../env_modules/src/sensor/SensorDevice.cpp)
- [`env_modules/src/sensor/SensorDispatch.cpp`](../env_modules/src/sensor/SensorDispatch.cpp)
- [`env_modules/src/sensor/SensorReadback.cpp`](../env_modules/src/sensor/SensorReadback.cpp)

</details>

<a id="unit-53"></a>

<details>
<summary>vsgraysim_sim_control · 主控 · 1</summary>

- [`app/sim_control/main.cpp`](../app/sim_control/main.cpp)

</details>

<a id="unit-54"></a>

<details>
<summary>vsgraysim_sim_service · 服务 · 4</summary>

- [`service/ModelLibrary.cpp`](../service/ModelLibrary.cpp)
- [`service/SimulationService.cpp`](../service/SimulationService.cpp)
- [`service/WebWorkspace.cpp`](../service/WebWorkspace.cpp)
- [`service/main.cpp`](../service/main.cpp)

</details>

<a id="unit-55"></a>

<details>
<summary>vsgraysim_simulation_scene · 设计、主控、显控、服务 · 3</summary>

- [`src/layer1_scene/DynamicMultiSpectralNode.cpp`](../src/layer1_scene/DynamicMultiSpectralNode.cpp)
- [`src/layer1_scene/MultiSpectralGeometryNode.cpp`](../src/layer1_scene/MultiSpectralGeometryNode.cpp)
- [`src/layer1_scene/SceneBuilder.cpp`](../src/layer1_scene/SceneBuilder.cpp)

</details>

<a id="unit-56"></a>

<details>
<summary>vsgraysim_solid_compiler · 设计、主控、显控、服务 · 1</summary>

- [`lib/solid_compiler/NativeSolidCompiler.cpp`](../lib/solid_compiler/NativeSolidCompiler.cpp)

</details>

<a id="unit-57"></a>

<details>
<summary>vsgraysim_spectral_sky · 设计、主控、显控、服务 · 5</summary>

- [`env_modules/src/EphemerisBridge.cpp`](../env_modules/src/EphemerisBridge.cpp)
- [`env_modules/src/PhysicalSky.cpp`](../env_modules/src/PhysicalSky.cpp)
- [`env_modules/src/sensor/SensorAtmosphere.cpp`](../env_modules/src/sensor/SensorAtmosphere.cpp)
- [`env_modules/src/sensor/SensorBand.cpp`](../env_modules/src/sensor/SensorBand.cpp)
- [`env_modules/src/sensor/SensorSky.cpp`](../env_modules/src/sensor/SensorSky.cpp)

</details>

<a id="unit-58"></a>

<details>
<summary>vsgraysim_telemetry · 设计、主控、显控 · 1</summary>

- [`lib/telemetry/TelemetryManager.cpp`](../lib/telemetry/TelemetryManager.cpp)

</details>

<a id="unit-59"></a>

<details>
<summary>vsgraysim_terrain_debris · 设计、主控、显控、服务 · 1</summary>

- [`src/earth/VoxelTerrainDebris.cpp`](../src/earth/VoxelTerrainDebris.cpp)

</details>

<a id="unit-60"></a>

<details>
<summary>vsgraysim_terrain_runtime · 设计、主控、显控、服务 · 2</summary>

- [`lib/terrain_runtime/Gravel.cpp`](../lib/terrain_runtime/Gravel.cpp)
- [`lib/terrain_runtime/TerrainRuntime.cpp`](../lib/terrain_runtime/TerrainRuntime.cpp)

</details>

<a id="unit-61"></a>

<details>
<summary>vsgraysim_terrain_stream · 设计、主控、显控、服务 · 3</summary>

- [`lib/terrain_stream/GroundDetails.cpp`](../lib/terrain_stream/GroundDetails.cpp)
- [`lib/terrain_stream/Meadow.cpp`](../lib/terrain_stream/Meadow.cpp)
- [`lib/terrain_stream/TerrainImageryStream.cpp`](../lib/terrain_stream/TerrainImageryStream.cpp)

</details>

<a id="unit-62"></a>

<details>
<summary>vsgraysim_usd_bridge · 设计、主控、显控、服务 · 1</summary>

- [`lib/usd_bridge/SceneUsd.cpp`](../lib/usd_bridge/SceneUsd.cpp)

</details>

<a id="unit-63"></a>

<details>
<summary>vsgraysim_vegetation_runtime · 设计、主控、显控、服务 · 6</summary>

- [`lib/vegetation_runtime/GrassBlade.cpp`](../lib/vegetation_runtime/GrassBlade.cpp)
- [`lib/vegetation_runtime/Species.cpp`](../lib/vegetation_runtime/Species.cpp)
- [`lib/vegetation_runtime/TreePart.cpp`](../lib/vegetation_runtime/TreePart.cpp)
- [`lib/vegetation_runtime/Understory.cpp`](../lib/vegetation_runtime/Understory.cpp)
- [`lib/vegetation_runtime/VegetationRuntime.cpp`](../lib/vegetation_runtime/VegetationRuntime.cpp)
- [`lib/vegetation_runtime/WoodyPlant.cpp`](../lib/vegetation_runtime/WoodyPlant.cpp)

</details>

<a id="unit-64"></a>

<details>
<summary>vsgraysim_view_environment · 设计、主控、显控、服务 · 2</summary>

- [`gui/viewport3d/NativeViewEnvironment.cpp`](../gui/viewport3d/NativeViewEnvironment.cpp)
- [`gui/viewport3d/ViewportConfig.cpp`](../gui/viewport3d/ViewportConfig.cpp)

</details>

<a id="unit-65"></a>

<details>
<summary>vsgraysim_viewport3d · 设计、主控、显控 · 15</summary>

- [`gui/audio/SceneAudioMixer.cpp`](../gui/audio/SceneAudioMixer.cpp)
- [`gui/audio/SceneAudioOutput.cpp`](../gui/audio/SceneAudioOutput.cpp)
- [`gui/native_earth/ProductCockpit.cpp`](../gui/native_earth/ProductCockpit.cpp)
- [`gui/native_earth/ProductFeatures.cpp`](../gui/native_earth/ProductFeatures.cpp)
- [`gui/native_earth/ProductMotion.cpp`](../gui/native_earth/ProductMotion.cpp)
- [`gui/native_earth/ProductScene.cpp`](../gui/native_earth/ProductScene.cpp)
- [`gui/native_earth/ProductTerrain.cpp`](../gui/native_earth/ProductTerrain.cpp)
- [`gui/native_earth/ProductViewport.cpp`](../gui/native_earth/ProductViewport.cpp)
- [`gui/viewport3d/CockpitHud.cpp`](../gui/viewport3d/CockpitHud.cpp)
- [`gui/viewport3d/CockpitInterior.cpp`](../gui/viewport3d/CockpitInterior.cpp)
- [`gui/viewport3d/CockpitPhotoPanel.cpp`](../gui/viewport3d/CockpitPhotoPanel.cpp)
- [`gui/viewport3d/CockpitSpatial.cpp`](../gui/viewport3d/CockpitSpatial.cpp)
- [`gui/viewport3d/SceneAudioFeature.cpp`](../gui/viewport3d/SceneAudioFeature.cpp)
- [`gui/viewport3d/SceneSpectralOutput.cpp`](../gui/viewport3d/SceneSpectralOutput.cpp)
- [`gui/viewport3d/TerrainEditFacade.cpp`](../gui/viewport3d/TerrainEditFacade.cpp)

</details>

<a id="unit-66"></a>

<details>
<summary>vsgraysim_voxel · 设计、主控、显控、服务 · 3</summary>

- [`lib/voxel/src/Connectivity.cpp`](../lib/voxel/src/Connectivity.cpp)
- [`lib/voxel/src/Grid.cpp`](../lib/voxel/src/Grid.cpp)
- [`lib/voxel/src/Query.cpp`](../lib/voxel/src/Query.cpp)

</details>

<a id="unit-67"></a>

<details>
<summary>vsgraysim_voxel_domain · 设计、主控、显控、服务 · 17</summary>

- [`src/earth/LegacyMeshLoader.cpp`](../src/earth/LegacyMeshLoader.cpp)
- [`src/earth/SceneWeather.cpp`](../src/earth/SceneWeather.cpp)
- [`src/earth/TiledVoxelTerrainPhysics.cpp`](../src/earth/TiledVoxelTerrainPhysics.cpp)
- [`src/earth/VoxelCrush.cpp`](../src/earth/VoxelCrush.cpp)
- [`src/earth/VoxelEarthPatch.cpp`](../src/earth/VoxelEarthPatch.cpp)
- [`src/earth/VoxelFracture.cpp`](../src/earth/VoxelFracture.cpp)
- [`src/earth/VoxelModelVoxelizer.cpp`](../src/earth/VoxelModelVoxelizer.cpp)
- [`src/earth/VoxelOcean.cpp`](../src/earth/VoxelOcean.cpp)
- [`src/earth/VoxelOceanOptics.cpp`](../src/earth/VoxelOceanOptics.cpp)
- [`src/earth/VoxelScene.cpp`](../src/earth/VoxelScene.cpp)
- [`src/earth/VoxelScenePackage.cpp`](../src/earth/VoxelScenePackage.cpp)
- [`src/earth/VoxelSculpt.cpp`](../src/earth/VoxelSculpt.cpp)
- [`src/earth/VoxelSensorMaterials.cpp`](../src/earth/VoxelSensorMaterials.cpp)
- [`src/earth/VoxelTerrain.cpp`](../src/earth/VoxelTerrain.cpp)
- [`src/earth/VoxelTerrainPages.cpp`](../src/earth/VoxelTerrainPages.cpp)
- [`src/earth/VoxelTerrainPhysics.cpp`](../src/earth/VoxelTerrainPhysics.cpp)
- [`src/earth/VoxelVolumeCodec.cpp`](../src/earth/VoxelVolumeCodec.cpp)

</details>

<a id="unit-68"></a>

<details>
<summary>vsgraysim_voxel_query · 设计、主控、显控、服务 · 1</summary>

- [`lib/scene_runtime/NativeVoxelQuery.cpp`](../lib/scene_runtime/NativeVoxelQuery.cpp)

</details>

<a id="unit-69"></a>

<details>
<summary>vsgraysim_voxel_vulkan · 设计、主控、显控、服务 · 15</summary>

- [`lib/rendering/NativeCloudShadow.cpp`](../lib/rendering/NativeCloudShadow.cpp)
- [`lib/rendering/NativeCloudTemporal.cpp`](../lib/rendering/NativeCloudTemporal.cpp)
- [`lib/rendering/NativeDirectionalShadow.cpp`](../lib/rendering/NativeDirectionalShadow.cpp)
- [`lib/rendering/NativeFramePreview.cpp`](../lib/rendering/NativeFramePreview.cpp)
- [`lib/rendering/NativeGpuClusters.cpp`](../lib/rendering/NativeGpuClusters.cpp)
- [`lib/rendering/NativeOceanSky.cpp`](../lib/rendering/NativeOceanSky.cpp)
- [`lib/rendering/NativeOceanWakeField.cpp`](../lib/rendering/NativeOceanWakeField.cpp)
- [`lib/rendering/NativeScreenLighting.cpp`](../lib/rendering/NativeScreenLighting.cpp)
- [`lib/rendering/NativeShadowPages.cpp`](../lib/rendering/NativeShadowPages.cpp)
- [`lib/rendering/NativeTemporalResolve.cpp`](../lib/rendering/NativeTemporalResolve.cpp)
- [`lib/rendering/NativeVoxelPresentation.cpp`](../lib/rendering/NativeVoxelPresentation.cpp)
- [`lib/rendering/NativeVoxelRenderer.cpp`](../lib/rendering/NativeVoxelRenderer.cpp)
- [`lib/rendering/VoxelOpaqueCommands.cpp`](../lib/rendering/VoxelOpaqueCommands.cpp)
- [`lib/rendering/VoxelViewPlan.cpp`](../lib/rendering/VoxelViewPlan.cpp)
- [`lib/rendering/VulkanDepthPyramid.cpp`](../lib/rendering/VulkanDepthPyramid.cpp)

</details>

<a id="unit-70"></a>

<details>
<summary>vsgraysim_vulkan_backend · 设计、主控、显控、服务 · 12</summary>

- [`lib/voxel_vulkan/ExternalDisplayBuffer.cpp`](../lib/voxel_vulkan/ExternalDisplayBuffer.cpp)
- [`lib/voxel_vulkan/GpuPageExchange.cpp`](../lib/voxel_vulkan/GpuPageExchange.cpp)
- [`lib/voxel_vulkan/VoxelDeviceContext.cpp`](../lib/voxel_vulkan/VoxelDeviceContext.cpp)
- [`lib/voxel_vulkan/VoxelFrameContext.cpp`](../lib/voxel_vulkan/VoxelFrameContext.cpp)
- [`lib/voxel_vulkan/VoxelGpuAllocator.cpp`](../lib/voxel_vulkan/VoxelGpuAllocator.cpp)
- [`lib/voxel_vulkan/VulkanComputeDispatch.cpp`](../lib/voxel_vulkan/VulkanComputeDispatch.cpp)
- [`lib/voxel_vulkan/VulkanFullscreenPass.cpp`](../lib/voxel_vulkan/VulkanFullscreenPass.cpp)
- [`lib/voxel_vulkan/VulkanGraphicsPipeline.cpp`](../lib/voxel_vulkan/VulkanGraphicsPipeline.cpp)
- [`lib/voxel_vulkan/VulkanPipelineCache.cpp`](../lib/voxel_vulkan/VulkanPipelineCache.cpp)
- [`lib/voxel_vulkan/VulkanPlatform.cpp`](../lib/voxel_vulkan/VulkanPlatform.cpp)
- [`lib/voxel_vulkan/VulkanRayScene.cpp`](../lib/voxel_vulkan/VulkanRayScene.cpp)
- [`lib/voxel_vulkan/VulkanSceneDevice.cpp`](../lib/voxel_vulkan/VulkanSceneDevice.cpp)

</details>

<a id="unit-71"></a>

<details>
<summary>vsgraysim_water_runtime · 设计、主控、显控、服务 · 2</summary>

- [`lib/water_runtime/Propagation.cpp`](../lib/water_runtime/Propagation.cpp)
- [`lib/water_runtime/WaterRuntime.cpp`](../lib/water_runtime/WaterRuntime.cpp)

</details>

<a id="unit-72"></a>

<details>
<summary>vsgraysim_web_view · 服务 · 2</summary>

- [`app/web_view/ModelSensorPreview.cpp`](../app/web_view/ModelSensorPreview.cpp)
- [`app/web_view/main.cpp`](../app/web_view/main.cpp)

</details>

<a id="unit-73"></a>

<details>
<summary>vsgraysim_world_physics · 设计、主控、显控、服务 · 3</summary>

- [`lib/adapters/physics/BulletVersion.cpp`](../lib/adapters/physics/BulletVersion.cpp)
- [`src/earth/VoxelBuoyancy.cpp`](../src/earth/VoxelBuoyancy.cpp)
- [`src/earth/VoxelDynamics.cpp`](../src/earth/VoxelDynamics.cpp)

</details>

<a id="unit-74"></a>

<details>
<summary>vsgraysim_world_raster · 设计、主控、显控、服务 · 2</summary>

- [`src/earth/EarthDataService.cpp`](../src/earth/EarthDataService.cpp)
- [`src/earth/TiledVoxelTerrain.cpp`](../src/earth/TiledVoxelTerrain.cpp)

</details>

<a id="unit-75"></a>

<details>
<summary>vsgraysim_world_runtime · 设计、主控、显控、服务 · 1</summary>

- [`lib/world_runtime/WorldRuntime.cpp`](../lib/world_runtime/WorldRuntime.cpp)

</details>

<a id="unit-76"></a>

<details>
<summary>vsgraysim_world_usd · 设计、主控、显控、服务 · 1</summary>

- [`lib/usd_bridge/VoxelUsdEdits.cpp`](../lib/usd_bridge/VoxelUsdEdits.cpp)

</details>
