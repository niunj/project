include(NativeSensor.cmake)
# -----------------------------------------------------------------------------
# rocky_env — 保留历史名称的产品环境/传感器适配库。
#
# 自研天空、云和海面由 vsgraysim_earth_environment 提供; 不链接第三方 Rocky。
# -----------------------------------------------------------------------------
add_library(vsgraysim_sensor_vulkan STATIC src/sensor/SensorAcceleration.cpp src/sensor/SensorAllocation.cpp src/sensor/SensorDispatch.cpp src/sensor/SensorDevice.cpp src/sensor/SensorReadback.cpp)
target_include_directories(vsgraysim_sensor_vulkan PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(vsgraysim_sensor_vulkan PUBLIC vsgraysim_vulkan_backend)
set_target_properties(vsgraysim_sensor_vulkan PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(BUILD_TESTING)
    find_program(sensor_glslang glslangValidator HINTS "$ENV{VULKAN_SDK}/bin" REQUIRED)
    set(sensor_fixtures)
    foreach(stage comp vert frag)
        set(source "${PROJECT_SOURCE_DIR}/tests/native_sensor_bindings.${stage}")
        set(output "${CMAKE_CURRENT_BINARY_DIR}/native_sensor_bindings.${stage}.spv")
        add_custom_command(OUTPUT "${output}" COMMAND "${sensor_glslang}" -V "${source}" -o "${output}"
                           DEPENDS "${source}" VERBATIM)
        list(APPEND sensor_fixtures "${output}")
    endforeach()
    add_executable(sim_native_sensor_vulkan ../tests/native_sensor_vulkan.cpp ${sensor_fixtures})
    target_compile_definitions(sim_native_sensor_vulkan PRIVATE SENSOR_FIXTURE="${CMAKE_CURRENT_BINARY_DIR}/native_sensor_bindings.")
    target_include_directories(sim_native_sensor_vulkan PRIVATE src/sensor)
    target_link_libraries(sim_native_sensor_vulkan PRIVATE vsgraysim_ray_dispatch vsgraysim_spectral_sky)
    add_test(NAME native_sensor_vulkan COMMAND sim_native_sensor_vulkan "${CMAKE_BINARY_DIR}/shaders")
    set_tests_properties(native_sensor_vulkan PROPERTIES TIMEOUT 90)
endif()

add_library(vsgraysim_sensor_model STATIC
    src/sensor/RadarBeam.cpp src/sensor/SensorScenario.cpp src/sensor/SensorInstance.cpp
    src/sensor/SensorScheduler.cpp src/sensor/GimbalModel.cpp)
target_include_directories(vsgraysim_sensor_model PUBLIC include PRIVATE "${PROJECT_SOURCE_DIR}/include" ${JSON_INCLUDE_DIR})
target_link_libraries(vsgraysim_sensor_model PUBLIC vsgraysim_simcore vsgraysim_spectral_sky)
set_target_properties(vsgraysim_sensor_model PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(vsgraysim_native_receiver STATIC src/sensor/GpuSensorRuntime.cpp
    src/sensor/NativeReceiver.cpp src/sensor/NativeCamera.cpp src/sensor/NativeRadar.cpp src/sensor/NativeSensorPreview.cpp)
target_link_libraries(vsgraysim_native_receiver PUBLIC vsgraysim_sensor_model vsgraysim_sensor_vulkan PRIVATE vsgraysim_receiver_kernels)
set_target_properties(vsgraysim_native_receiver vsgraysim_receiver_kernels PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(vsgraysim_environment_receiver STATIC src/sensor/RadarStages.cpp)
target_include_directories(vsgraysim_environment_receiver PUBLIC include PRIVATE src)
target_link_libraries(vsgraysim_environment_receiver PUBLIC vsgraysim_native_receiver vsgraysim_earth_environment)
set_target_properties(vsgraysim_environment_receiver PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Independent reference for differential tests. Never pull the old G-buffer,
# command graphs or file-based shader loader into a product by linking it.
add_library(vsgraysim_sensor_reference STATIC EXCLUDE_FROM_ALL
    src/sensor/ShaderPath.cpp src/sensor/SensorPipeline.cpp
    src/sensor/GpuContext.cpp src/sensor/SensorComputeCommand.cpp
    src/sensor/BandRT.cpp src/sensor/GBufferPool.cpp
    src/sensor/SharedSceneResources.cpp src/sensor/SceneSource.cpp
    src/sensor/RadarChain.cpp)
target_include_directories(vsgraysim_sensor_reference PRIVATE src ${JSON_INCLUDE_DIR} "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(vsgraysim_sensor_reference PUBLIC vsgraysim_environment_receiver)
set_target_properties(vsgraysim_sensor_reference PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ---- 冒烟测试 (无窗口): 自研天空链路 ----
add_executable(env_smoke_sky tests/smoke_sky.cpp)
target_include_directories(env_smoke_sky PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(env_smoke_sky PRIVATE vsgraysim_environment_receiver)
set_target_properties(env_smoke_sky PROPERTIES
    BUILD_RPATH_USE_ORIGIN TRUE
    BUILD_RPATH "$ORIGIN/../lib;${VSGRAYSIM_ENGINE_RPATH_DIRS};${VSGRAYSIM_BASE_ROOT}/lib")
target_link_options(env_smoke_sky PRIVATE "-Wl,--disable-new-dtags")

# ---- 冒烟测试 (无窗口): Ocean 波场/采样/控制链路 ----
add_executable(env_smoke_ocean tests/smoke_ocean.cpp)
target_link_libraries(env_smoke_ocean PRIVATE vsgraysim_environment_receiver)
set_target_properties(env_smoke_ocean PROPERTIES
    BUILD_RPATH_USE_ORIGIN TRUE
    BUILD_RPATH "$ORIGIN/../lib;${VSGRAYSIM_ENGINE_RPATH_DIRS};${VSGRAYSIM_BASE_ROOT}/lib")
target_link_options(env_smoke_ocean PRIVATE "-Wl,--disable-new-dtags")

# ---- 冒烟测试 (无窗口): Cloud 多层/控制/查询链路 ----
add_executable(env_smoke_cloud tests/smoke_cloud.cpp)
target_link_libraries(env_smoke_cloud PRIVATE vsgraysim_environment_receiver)
set_target_properties(env_smoke_cloud PROPERTIES
    BUILD_RPATH_USE_ORIGIN TRUE
    BUILD_RPATH "$ORIGIN/../lib;${VSGRAYSIM_ENGINE_RPATH_DIRS};${VSGRAYSIM_BASE_ROOT}/lib")
target_link_options(env_smoke_cloud PRIVATE "-Wl,--disable-new-dtags")

# ---- 独立可视化验证程序 ----
add_executable(cloud_viewpoints tools/cloud_viewpoints.cpp)
target_link_libraries(cloud_viewpoints PRIVATE vsgraysim_sensor_reference vsgraysim_earth_environment vsgraysim_core)
target_include_directories(cloud_viewpoints PRIVATE "${CMAKE_SOURCE_DIR}/env_modules/src" "${CMAKE_SOURCE_DIR}/lib/voxel_earth/src" "${CMAKE_SOURCE_DIR}/include")

add_executable(voxel_model_states tools/voxel_model_states.cpp)
target_link_libraries(voxel_model_states PRIVATE vsgraysim_native_publication)

if(BUILD_TESTING AND UNIX)
    add_executable(sim_native_gpu_tasks ../tests/native_gpu_tasks.cpp)
    target_link_libraries(sim_native_gpu_tasks PRIVATE vsgraysim_native_receiver)
    add_test(NAME native_gpu_task_graph COMMAND sim_native_gpu_tasks)
    add_test(NAME native_gpu_single_queue COMMAND sim_native_gpu_tasks)
    set_tests_properties(native_gpu_single_queue PROPERTIES ENVIRONMENT "VSGRAYSIM_GPU_QUEUES=1")
endif()
