cmake_minimum_required(VERSION 3.22)
include(cmake/NoLegacyGraphics.cmake)

option(VSGRAYSIM_PHYSICS_ONLY "Build and verify the standalone Bullet physics library" OFF)
if(VSGRAYSIM_PHYSICS_ONLY)
    project(vsgraysimulation_physics LANGUAGES C CXX)
    include(CTest)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(VSGRAYSIM_DEPENDENCY_SOURCE "${PROJECT_SOURCE_DIR}/third_party")
    set(JSON_INCLUDE_DIR "${VSGRAYSIM_DEPENDENCY_SOURCE}/support/json/include")
    add_library(spdlog::spdlog INTERFACE IMPORTED)
    set_property(TARGET spdlog::spdlog PROPERTY INTERFACE_INCLUDE_DIRECTORIES
        "${VSGRAYSIM_DEPENDENCY_SOURCE}/support/spdlog/include")
    include(cmake/SourceBullet.cmake)
    add_subdirectory(lib/simcore)
    add_subdirectory(lib/objloader)
    include(cmake/NativePhysics.cmake)
    include(cmake/NativeBoundary.cmake)
    return()
endif()

option(VSGRAYSIM_RENDER_ONLY "Build the standalone native Vulkan renderer" OFF)
option(VSGRAYSIM_NATIVE_EARTH "Include local raster/volume catalogs in the standalone Vulkan viewer" OFF)
if(VSGRAYSIM_RENDER_ONLY)
    project(vsgraysimulation LANGUAGES CXX)
    include(CTest)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    if(VULKAN_SDK)
        set(ENV{VULKAN_SDK} "${VULKAN_SDK}")
        list(PREPEND CMAKE_PREFIX_PATH "${VULKAN_SDK}")
    endif()
    find_package(Vulkan REQUIRED)
    add_subdirectory(lib/voxel_vulkan)
    option(VSGRAYSIM_NATIVE_ASSETS "Build the native model page compiler" OFF)
    if(VSGRAYSIM_NATIVE_EARTH OR VSGRAYSIM_NATIVE_ASSETS)
        enable_language(C)
        set(VSGRAYSIM_DEPENDENCY_SOURCE "${PROJECT_SOURCE_DIR}/third_party")
        include(cmake/ThirdPartyBase.cmake)
        vsgraysim_prepare_base()
    endif()
    if(VSGRAYSIM_NATIVE_ASSETS)
        set(ZLIB_INCLUDE_DIR "${VSGRAYSIM_BASE_ROOT}/include" CACHE PATH "Bundled zlib headers")
        set(ZLIB_LIBRARY "${VSGRAYSIM_BASE_ROOT}/lib/x86_64-linux-gnu/libz.so" CACHE FILEPATH "Bundled zlib")
        find_package(ZLIB REQUIRED)
        include(cmake/SourceAssimp.cmake)
        option(VSGRAYSIM_ENABLE_USD "Build OpenUSD for native model import" OFF)
        if(VSGRAYSIM_ENABLE_USD)
            include(cmake/SourceOpenUSD.cmake)
        endif()
        add_subdirectory(lib/voxel_assets)
    endif()
    if(VSGRAYSIM_NATIVE_EARTH)
        set(SIM_GDAL_INCLUDE "${VSGRAYSIM_BASE_ROOT}/include")
        set(SIM_GDAL_LIBRARY "${VSGRAYSIM_BASE_ROOT}/lib/libgdal.so")
        add_subdirectory(lib/earth_tiles)
        add_subdirectory(lib/terrain_stream)
    endif()
    if(NOT TARGET vsgraysim_solid_compiler)
        add_subdirectory(lib/solid_compiler)
    endif()
    add_subdirectory(lib/rendering)
    option(VSGRAYSIM_NATIVE_QT "Build the Qt Vulkan Earth window with the local catalog adapter" OFF)
    if(VSGRAYSIM_NATIVE_QT)
        if(NOT VSGRAYSIM_NATIVE_EARTH)
            message(FATAL_ERROR "The Vulkan Earth window requires VSGRAYSIM_NATIVE_EARTH=ON")
        endif()
        set(QT_SKIP_AUTO_PLUGIN_INCLUSION ON)
        find_package(Qt6 6.12 REQUIRED COMPONENTS Gui)
        add_subdirectory(gui/native_earth)
    endif()
    include(cmake/NativeBoundary.cmake)
    include(cmake/NativeVoxelPackage.cmake)
    return()
endif()

# Resolve the site SDKs before enabling CUDA. On a new machine CMake can
# use CUDACXX, nvcc on PATH or its normal CUDA installation discovery.
set(THIRD_PARTY_ROOT "/home/mte/Code" CACHE PATH "Optional local Qt/CUDA/Vulkan SDK root")
if(NOT CUDAToolkit_ROOT AND EXISTS "${THIRD_PARTY_ROOT}/Cuda/cuda-12.4/bin/nvcc")
    set(CUDAToolkit_ROOT "${THIRD_PARTY_ROOT}/Cuda/cuda-12.4" CACHE PATH "CUDA Toolkit")
endif()
if(NOT CMAKE_CUDA_COMPILER AND NOT DEFINED ENV{CUDACXX} AND EXISTS "${CUDAToolkit_ROOT}/bin/nvcc")
    set(CMAKE_CUDA_COMPILER "${CUDAToolkit_ROOT}/bin/nvcc" CACHE FILEPATH "CUDA compiler")
endif()
# 架构列表在 project() 之前设置, 避免 CMake 在识别阶段探测本机架构
set(CMAKE_CUDA_ARCHITECTURES "75;86;89;90" CACHE STRING "CUDA architectures")

project(vsgraysimulation LANGUAGES CXX CUDA)
if(CMAKE_INSTALL_PREFIX_INITIALIZED_TO_DEFAULT)
    set(CMAKE_INSTALL_PREFIX "${CMAKE_BINARY_DIR}/install" CACHE PATH "Installation prefix" FORCE)
endif()
include(CTest)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CUDA_STANDARD 17)
set(CMAKE_CUDA_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build configuration" FORCE)
endif()

# -----------------------------------------------------------------------------
# Dependency roots (pre-installed third-party tree at /home/mte/Code)
# -----------------------------------------------------------------------------

if(NOT VULKAN_SDK)
    if(DEFINED ENV{VULKAN_SDK} AND NOT "$ENV{VULKAN_SDK}" STREQUAL "")
        set(VULKAN_SDK "$ENV{VULKAN_SDK}" CACHE PATH "Vulkan SDK")
    elseif(IS_DIRECTORY "${THIRD_PARTY_ROOT}/vulkan/1.3.296.0/x86_64")
        set(VULKAN_SDK "${THIRD_PARTY_ROOT}/vulkan/1.3.296.0/x86_64" CACHE PATH "Vulkan SDK")
    endif()
endif()
if(VULKAN_SDK)
    set(ENV{VULKAN_SDK} "${VULKAN_SDK}")
    list(PREPEND CMAKE_PREFIX_PATH "${VULKAN_SDK}")
endif()

# The engine family is always compiled from repository-owned source trees.
# External SDK roots are configured above and recorded in dependency-report.json.
option(VSGRAYSIM_BUILD_GUI "Build Qt software front-ends" ON)
option(VSGRAYSIM_BUILD_SERVICE "Build the independent simulation service" ON)
option(VSGRAYSIM_ENABLE_VSG "Retired graphics compatibility flag (forced OFF)" OFF)
include(cmake/Dependencies.cmake)

option(VSGRAYSIM_ENABLE_USD "Build OpenUSD from source and enable scene USD export" ON)
if(VSGRAYSIM_ENABLE_USD)
    include(cmake/SourceOpenUSD.cmake)
endif()

add_subdirectory(lib/objloader)
add_subdirectory(lib/simcore)
include(lib/adapters/Dependencies.cmake)
add_subdirectory(lib/adapters)
add_subdirectory(lib/usd_bridge)
add_subdirectory(lib/scene_authoring)
add_subdirectory(lib/radio_propagation)

# -----------------------------------------------------------------------------
# vsgraysim_product_dispatch — B5 分发时序桥接 (ProductFrame → 传输帧映射 +
# stages/链接/供电门控)。与仿真控制共享实现 (见 lib/product_dispatch/CMakeLists.txt)。
# -----------------------------------------------------------------------------
add_subdirectory(lib/product_dispatch)

# -----------------------------------------------------------------------------
# rocky_env: sky / cloud / ocean environment modules (independent static lib;
# see env_modules/). Scene publication is independent of viewport execution.
# -----------------------------------------------------------------------------
set(VSGRAYSIM_EARTH_PRODUCT_ADAPTERS ON)
add_subdirectory(lib/voxel_earth)
add_subdirectory(lib/terrain_stream)
add_subdirectory(lib/scene_publication)
add_subdirectory(lib/voxel_scene_graph)
add_subdirectory(env_modules)
add_subdirectory(lib/rendering)

# -----------------------------------------------------------------------------
# Full-product compatibility dependencies
# -----------------------------------------------------------------------------
add_library(vsgraysim_common INTERFACE)
target_link_libraries(vsgraysim_common INTERFACE vsgraysim_simcore)
target_include_directories(vsgraysim_common INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${JSON_INCLUDE_DIR}
    ${GLM_INCLUDE_DIR}
    ${SPDLOG_INCLUDE_DIR}
)
target_link_libraries(vsgraysim_common INTERFACE
    Vulkan::Vulkan
    CUDA::cudart
    CUDA::cuda_driver
    Threads::Threads
    ZLIB::ZLIB
)

# -----------------------------------------------------------------------------
# CUDA signal processing library (Layer 3 kernels)
# -----------------------------------------------------------------------------
add_library(vsgraysim_cuda SHARED
    cuda/signal_processing.cu
)
target_link_libraries(vsgraysim_cuda PRIVATE CUDA::cudart)
target_include_directories(vsgraysim_cuda PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
set_target_properties(vsgraysim_cuda PROPERTIES CUDA_SEPARABLE_COMPILATION ON)

# -----------------------------------------------------------------------------
# Core simulation static library (Layers 0-5 + kernel + broker)
# -----------------------------------------------------------------------------
file(GLOB_RECURSE VSGRAYSIM_SRC
    "${CMAKE_CURRENT_SOURCE_DIR}/src/layer1_scene/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/layer2_rt/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/layer3_cuda/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/layer3b_signal/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/layer4_sched/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Simulation.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/broker/EquipmentDataSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/broker/VoxelEquipmentProcess.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/broker/VoxelEquipmentSource.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/workspace/*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/earth/VoxelSensorSession.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/earth/VoxelEquipmentRuntime.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/earth/ScenePresentation.cpp"
)

add_library(vsgraysim_radio_scene STATIC src/earth/RadioStudy.cpp src/earth/RadioValidation.cpp)
target_link_libraries(vsgraysim_radio_scene PUBLIC vsgraysim_voxel_domain vsgraysim_radio_products)
target_include_directories(vsgraysim_radio_scene PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/env_modules/include")

include(cmake/NativePhysics.cmake)
add_library(vsgraysim_acoustics STATIC src/earth/SceneAcoustics.cpp src/earth/DepthSounder.cpp)
target_link_libraries(vsgraysim_acoustics PUBLIC vsgraysim_voxel_domain)
add_library(vsgraysim_terrain_debris STATIC src/earth/VoxelTerrainDebris.cpp)
target_link_libraries(vsgraysim_terrain_debris PUBLIC vsgraysim_physics vsgraysim_voxel_domain)
# Keep the historical scatter API on the same native device and ray kernel.
list(REMOVE_ITEM VSGRAYSIM_SRC "${CMAKE_CURRENT_SOURCE_DIR}/src/layer2_rt/RayTracingPipelineWrap.cpp")
add_library(vsgraysim_ray_dispatch STATIC src/layer2_rt/RayTracingPipelineWrap.cpp)
target_include_directories(vsgraysim_ray_dispatch PUBLIC "${JSON_INCLUDE_DIR}")
target_link_libraries(vsgraysim_ray_dispatch PUBLIC vsgraysim_sensor_vulkan PRIVATE spdlog::spdlog)
set_target_properties(vsgraysim_ray_dispatch PROPERTIES POSITION_INDEPENDENT_CODE ON)
# Authoring and serialization must remain usable without a graphics device.
add_library(vsgraysim_project STATIC
    src/products/SceneProduct.cpp src/products/TerrainProduct.cpp
    src/project/ProjectManager.cpp src/project/ProjectSerializer.cpp src/project/UndoRedoSystem.cpp
    src/terrain/BrushEngine.cpp src/terrain/LayerStack.cpp src/terrain/TerrainSystem.cpp src/terrain/TileStore.cpp)
target_include_directories(vsgraysim_project PUBLIC include PRIVATE "${VSGRAYSIM_BASE_ROOT}/include")
target_link_libraries(vsgraysim_project PUBLIC glm::glm nlohmann_json::nlohmann_json
    PRIVATE vsgraysim_usd_bridge spdlog::spdlog ZLIB::ZLIB "${VSGRAYSIM_BASE_ROOT}/lib/libzip.so")

# Control, IPC and recorder clients never construct a scene graph or viewport.
add_library(vsgraysim_broker STATIC
    src/broker/BrokerNet.cpp src/broker/EquipmentRegistry.cpp
    src/broker/FrameRecorder.cpp src/broker/GpuBuffer.cpp src/broker/RadarFrameCodec.cpp
    src/broker/SimDataBroker.cpp)
target_include_directories(vsgraysim_broker PUBLIC include)
target_link_libraries(vsgraysim_broker PUBLIC vsgraysim_ipc CUDA::cudart nlohmann_json::nlohmann_json
    PRIVATE spdlog::spdlog)
add_library(vsgraysim_clock STATIC src/kernel/TimingBus.cpp)
target_link_libraries(vsgraysim_clock PUBLIC vsgraysim_simcore vsgraysim_project PRIVATE spdlog::spdlog)

set(scene_sources
    "${CMAKE_CURRENT_SOURCE_DIR}/src/layer1_scene/SceneBuilder.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/layer1_scene/DynamicMultiSpectralNode.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/layer1_scene/MultiSpectralGeometryNode.cpp")
add_library(vsgraysim_simulation_scene STATIC ${scene_sources})
target_link_libraries(vsgraysim_simulation_scene PUBLIC vsgraysim_physics vsgraysim_voxel_domain
    PRIVATE vsgraysim_asset_stream vsgraysim_obj_mesh spdlog::spdlog)
list(REMOVE_ITEM VSGRAYSIM_SRC ${scene_sources} "${CMAKE_CURRENT_SOURCE_DIR}/src/layer1_scene/DisplayAsset.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/layer1_scene/TerrainSystem.cpp")
add_library(vsgraysim_editable_terrain STATIC src/layer1_scene/TerrainSystem.cpp)
target_include_directories(vsgraysim_editable_terrain PUBLIC include)
target_link_libraries(vsgraysim_editable_terrain PUBLIC glm::glm PRIVATE spdlog::spdlog)
add_subdirectory(lib/world_runtime)
add_library(vsgraysim_runtime STATIC ${VSGRAYSIM_SRC})
target_link_libraries(vsgraysim_runtime PUBLIC vsgraysim::world_runtime vsgraysim_simulation_scene vsgraysim_editable_terrain vsgraysim_ray_dispatch vsgraysim_clock vsgraysim_broker)
# BrokerNet (src/broker) 依赖 IPC 传输层 (ShmTransport) 实现跨进程链路网关
target_link_libraries(vsgraysim_runtime PUBLIC vsgraysim_acoustics vsgraysim_terrain_debris vsgraysim_sensor_scene vsgraysim_common vsgraysim_cuda vsgraysim_ipc
                                            vsgraysim_obj_mesh vsgraysim_native_receiver "${VSGRAYSIM_BASE_ROOT}/lib/libzip.so")
target_link_libraries(vsgraysim_runtime PRIVATE vsgraysim_native_publication vsgraysim::process_runtime vsgraysim_asset_stream vsgraysim_radio_scene)
# The standalone window and product applications use the same native viewport.
# A server-only build must not gain a Qt Widgets or window-system dependency.
add_library(vsgraysim_core STATIC src/layer5_vis/SimulationWindow.cpp)
target_link_libraries(vsgraysim_core PUBLIC vsgraysim_runtime vsgraysim_native_publication)
if(VSGRAYSIM_BUILD_GUI)
    target_sources(vsgraysim_core PRIVATE src/layer5_vis/Visualizer.cpp src/layer5_vis/RadarScope.cpp)
    target_compile_definitions(vsgraysim_core PRIVATE VOXEL_WINDOWED_SDK=1)
    target_link_libraries(vsgraysim_core PRIVATE vsgraysim_viewport3d)
endif()
add_library(vsgraysim_deployment_adapter STATIC lib/scene_authoring/VoxelDeploymentAdapter.cpp)
target_link_libraries(vsgraysim_deployment_adapter PUBLIC scene_deployment vsgraysim_runtime)
add_subdirectory(lib/engine)


add_executable(voxel_target_sim tools/voxel_target_sim.cpp)
target_include_directories(voxel_target_sim PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/earth" "${CMAKE_CURRENT_SOURCE_DIR}/env_modules/src")
target_compile_definitions(voxel_target_sim PRIVATE SIM_SOURCE_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(voxel_target_sim PRIVATE vsgraysim_terrain_debris)
target_link_options(voxel_target_sim PRIVATE "-Wl,--disable-new-dtags")

add_executable(voxel_scene tools/voxel_scene.cpp)
target_link_libraries(voxel_scene PRIVATE vsgraysim_radio_scene spdlog::spdlog)
voxel_use_adapter(voxel_scene bullet)
set_target_properties(voxel_scene PROPERTIES BUILD_RPATH "${VSGRAYSIM_BASE_ROOT}/lib")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(voxel_scene PRIVATE "-Wl,--disable-new-dtags")
endif()

add_executable(vsgraysim_native_export tools/native_voxel_export.cpp tools/native_voxel_coast_display.cpp)
target_include_directories(vsgraysim_native_export SYSTEM PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/assimp/contrib/stb")
target_link_libraries(vsgraysim_native_export PRIVATE vsgraysim_native_publication)

add_executable(earth_voxel_bake tools/earth_voxel_bake.cpp)
target_link_libraries(earth_voxel_bake PRIVATE vsgraysim_voxel_domain)
set_target_properties(earth_voxel_bake PROPERTIES BUILD_RPATH "${VSGRAYSIM_BASE_ROOT}/lib")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_options(earth_voxel_bake PRIVATE "-Wl,--disable-new-dtags")
endif()

# -----------------------------------------------------------------------------
# (The legacy distributed system framework src/system + src/systems, the
#  DDS/protobuf transport layer and the console entry points were removed.
#  The Qt6 GUI (vsgraysim_gui: launcher + terrain / scene / simulation /
#  radar / SAR / infrared modules) is the only front-end; cross-software
#  data distribution is handled by SimDataBroker (GPU handle transfer).)
# -----------------------------------------------------------------------------

# Bake RPATHs into the binary so users do not have to manually set
# LD_LIBRARY_PATH for full-product Vulkan, vendor and project libraries.
set(_rpath_dirs
    "${CMAKE_BINARY_DIR}"
    "${VULKAN_SDK}/lib"
    ${VSGRAYSIM_ENGINE_RPATH_DIRS}
    ${VSGRAYSIM_BASE_LIB_DIRS}
)
if(CUDAToolkit_FOUND)
    list(APPEND _rpath_dirs "${CUDAToolkit_LIBRARY_DIR}")
endif()
if(VSGRAYSIM_ENABLE_USD)
    list(APPEND _rpath_dirs "${USD_ROOT}/lib")
endif()
list(REMOVE_DUPLICATES _rpath_dirs)
set_target_properties(voxel_target_sim PROPERTIES BUILD_RPATH "${_rpath_dirs}")
file(RELATIVE_PATH _rel "${CMAKE_BINARY_DIR}" "${CMAKE_SOURCE_DIR}")
set_target_properties(vsgraysim_cuda PROPERTIES
    BUILD_RPATH_USE_ORIGIN TRUE
    BUILD_RPATH "$<TARGET_FILE_DIR:CUDA::cudart>"
    INSTALL_RPATH "$ORIGIN;$ORIGIN/../lib")

# -----------------------------------------------------------------------------
# GLSL -> SPIR-V assets from the selected Vulkan SDK
# -----------------------------------------------------------------------------
find_program(GLSLC glslangValidator HINTS "${VULKAN_SDK}/bin" REQUIRED)
set(RT_SHADER_SPVS)
foreach(_src raygen.rgen closesthit.rchit miss.rmiss)
    set(_shader "${CMAKE_CURRENT_SOURCE_DIR}/shaders/${_src}")
    set(_spv "${CMAKE_BINARY_DIR}/shaders/${_src}.spv")
    add_custom_command(
        OUTPUT "${_spv}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_BINARY_DIR}/shaders"
        COMMAND "${GLSLC}" --target-env vulkan1.2 "-I${CMAKE_CURRENT_SOURCE_DIR}/shaders"
                -V -o "${_spv}" "${_shader}"
        DEPENDS "${_shader}" "${CMAKE_CURRENT_SOURCE_DIR}/shaders/vsgraysim_glsl_structs.glsl"
                "${CMAKE_CURRENT_SOURCE_DIR}/shaders/atmosphere_common.glsl"
        COMMENT "Compiling ${_src} -> SPIR-V" VERBATIM)
    list(APPEND RT_SHADER_SPVS "${_spv}")
endforeach()

# -----------------------------------------------------------------------------
# Install shaders & config next to the binary
# -----------------------------------------------------------------------------
if(NOT CMAKE_BINARY_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/workspace")
    if(NOT EXISTS "${CMAKE_BINARY_DIR}/models" AND NOT IS_SYMLINK "${CMAKE_BINARY_DIR}/models")
        file(CREATE_LINK "${CMAKE_CURRENT_SOURCE_DIR}/models" "${CMAKE_BINARY_DIR}/models" SYMBOLIC)
    endif()
    if(NOT EXISTS "${CMAKE_BINARY_DIR}/workspace/terrains" AND NOT IS_SYMLINK "${CMAKE_BINARY_DIR}/workspace/terrains")
        file(CREATE_LINK "${CMAKE_CURRENT_SOURCE_DIR}/models/Terrain/Templates" "${CMAKE_BINARY_DIR}/workspace/terrains" SYMBOLIC)
    endif()
endif()
add_custom_target(vsgraysim_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders
        ${CMAKE_BINARY_DIR}/shaders
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/config
        ${CMAKE_BINARY_DIR}/config
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/workspace/scenes
        ${CMAKE_BINARY_DIR}/workspace/scenes
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/fonts
        ${CMAKE_BINARY_DIR}/fonts
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        ${CMAKE_CURRENT_SOURCE_DIR}/assets
        ${CMAKE_BINARY_DIR}/assets
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders ${CMAKE_CURRENT_SOURCE_DIR}/config
            ${CMAKE_CURRENT_SOURCE_DIR}/workspace ${CMAKE_CURRENT_SOURCE_DIR}/fonts ${CMAKE_CURRENT_SOURCE_DIR}/assets
            ${RT_SHADER_SPVS}
)

# -----------------------------------------------------------------------------
if(TARGET sim_native_sensor_vulkan)
    add_dependencies(sim_native_sensor_vulkan vsgraysim_assets)
endif()

# 算法抽象层 (不依赖 Qt)
# -----------------------------------------------------------------------------
add_subdirectory(lib/algo)

# -----------------------------------------------------------------------------
# IPC 通信层 (不依赖 Qt)
# -----------------------------------------------------------------------------
add_subdirectory(lib/ipc)

# -----------------------------------------------------------------------------
# 遥测库 (不依赖 Qt)
# -----------------------------------------------------------------------------
add_subdirectory(lib/telemetry)

# -----------------------------------------------------------------------------
# 平台运动模型库 (不依赖 Qt)
# -----------------------------------------------------------------------------
add_subdirectory(lib/platform)
if(BUILD_TESTING)
    add_executable(scene_package tools/scene_package.cpp)
    target_link_libraries(scene_package PRIVATE vsgraysim_runtime)
    set_target_properties(scene_package PROPERTIES BUILD_RPATH "${VSGRAYSIM_BASE_ROOT}/lib")
    target_link_options(scene_package PRIVATE "-Wl,--disable-new-dtags")
    add_subdirectory(tests)
endif()

# -----------------------------------------------------------------------------
# Qt6 GUI front-end
# -----------------------------------------------------------------------------
if(VSGRAYSIM_BUILD_GUI OR VSGRAYSIM_BUILD_SERVICE)
    # Qt6 查找 (在 root 中调用, 确保子目录均可见 Qt6::Widgets 等目标)
    # 跳过 Qt 插件自动包含: 官方 Qt 二进制的 Gui 插件依赖 Qt6WaylandClient,
    # 而本机未安装 Wayland 开发库, 插件链会导致 find_package(Qt6 Gui) 失败。
    set(QT_SKIP_AUTO_PLUGIN_INCLUSION ON CACHE BOOL "Skip Qt auto plugin inclusion")
    set(QT6_ROOT "${THIRD_PARTY_ROOT}/Qt6" CACHE PATH "Qt6 install root")
    set(QT6_PREFIX "${QT6_ROOT}/6.12.0/gcc_64" CACHE PATH "External Qt SDK prefix")
    if(NOT Qt6_DIR AND EXISTS "${QT6_PREFIX}/lib/cmake/Qt6/Qt6Config.cmake")
        set(Qt6_DIR "${QT6_PREFIX}/lib/cmake/Qt6" CACHE PATH "Qt6 CMake package directory")
    endif()
    if(VSGRAYSIM_BUILD_GUI)
        find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui Widgets Network OPTIONAL_COMPONENTS Multimedia)
    else()
        find_package(Qt6 6.12 REQUIRED COMPONENTS Core Network)
    endif()

    # Qt6 RPATH (供 gui/ 和 app/ 共用)
    set(VSGRAYSIM_GUI_RPATH_DIRS
        "${CMAKE_BINARY_DIR}"
        "${VULKAN_SDK}/lib"
        ${VSGRAYSIM_ENGINE_RPATH_DIRS}
        "${QT6_PREFIX}/lib"
        ${VSGRAYSIM_BASE_LIB_DIRS}
    )
    if(CUDAToolkit_FOUND)
        list(APPEND VSGRAYSIM_GUI_RPATH_DIRS "${CUDAToolkit_LIBRARY_DIR}")
    endif()
    if(VSGRAYSIM_ENABLE_USD)
        list(APPEND VSGRAYSIM_GUI_RPATH_DIRS "${USD_ROOT}/lib")
    endif()
    list(REMOVE_DUPLICATES VSGRAYSIM_GUI_RPATH_DIRS)

    add_subdirectory(service)
    if(VSGRAYSIM_BUILD_GUI)
        add_subdirectory(gui)
        add_subdirectory(app)
    endif()
endif()

include(cmake/NativeBoundary.cmake)
vsgraysim_write_dependency_report()
