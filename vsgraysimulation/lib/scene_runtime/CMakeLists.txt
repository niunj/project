cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(VoxelSceneRuntime LANGUAGES CXX)
    include(CTest)
endif()
foreach(module asset_runtime view_runtime nature_runtime terrain_runtime vegetation_runtime)
    if(NOT TARGET vsgraysim_${module})
        add_subdirectory(../${module} "${CMAKE_BINARY_DIR}/lib/${module}")
    endif()
endforeach()
get_filename_component(public_headers "${CMAKE_CURRENT_SOURCE_DIR}/../../include" ABSOLUTE)
add_library(vsgraysim_voxel_query STATIC "NativeVoxelQuery.cpp")
target_include_directories(vsgraysim_voxel_query PUBLIC "$<BUILD_INTERFACE:${public_headers}>")
target_compile_features(vsgraysim_voxel_query PUBLIC cxx_std_20)
add_library(vsgraysim::query ALIAS vsgraysim_voxel_query)

# CPU-only snapshot, terrain selection, lighting preparation and environment.
add_library(vsgraysim_scene_runtime STATIC
    "NativeVoxelScene.cpp" "NativeEarth.cpp" "NativeEarthLayerQueue.cpp"
    "NativeEnvironment.cpp" "NativeFoliage.cpp" "VegetationPages.cpp" "VegetationDraws.cpp" "NativeVoxelLighting.cpp")
add_library(vsgraysim::scene_runtime ALIAS vsgraysim_scene_runtime)
target_link_libraries(vsgraysim_scene_runtime PUBLIC vsgraysim_voxel_query vsgraysim::asset_runtime vsgraysim::nature_runtime
    PRIVATE vsgraysim::view_runtime vsgraysim::vegetation_runtime)
target_compile_features(vsgraysim_scene_runtime PUBLIC cxx_std_20)
set_target_properties(vsgraysim_scene_runtime PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME scene_runtime)
set_target_properties(vsgraysim_voxel_query PROPERTIES POSITION_INDEPENDENT_CODE ON EXPORT_NAME query)
if(BUILD_TESTING)
    add_executable(sim_scene_runtime_contracts tests/contracts.cpp)
    target_link_libraries(sim_scene_runtime_contracts PRIVATE vsgraysim::scene_runtime)
    add_test(NAME scene_runtime_contracts COMMAND sim_scene_runtime_contracts)
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(GNUInstallDirs)
    include(CMakePackageConfigHelpers)
    set(VOXEL_INSTALL_FOUNDATION ON)
    add_subdirectory(../foundation "${CMAKE_BINARY_DIR}/lib/foundation")
    set(pkg "${CMAKE_INSTALL_LIBDIR}/cmake/VoxelSceneRuntime")
    install(TARGETS vsgraysim_scene_runtime vsgraysim_voxel_query vsgraysim_nature_runtime vsgraysim_water_runtime vsgraysim_terrain_runtime vsgraysim_vegetation_runtime EXPORT VoxelSceneRuntimeTargets
        INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    install(FILES "${public_headers}/vsgraysim/nature/SurfaceSystems.h" "${public_headers}/vsgraysim/nature/EnvironmentSystems.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim/nature")
    install(DIRECTORY "${public_headers}/vsgraysim/water_runtime" "${public_headers}/vsgraysim/terrain_runtime" "${public_headers}/vsgraysim/vegetation_runtime" "${public_headers}/vsgraysim/scene_runtime" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim")
    foreach(header NativeVoxelScene NativeVoxelQuery NativeVoxelLighting NativeVoxelOverlay
            NativeEarth NativeEarthLayerQueue NativeEnvironment NativeCloud NativeFoliage)
        install(FILES "${public_headers}/vsgraysim/render/${header}.h"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim/render")
    endforeach()
    configure_package_config_file(VoxelSceneRuntimeConfig.cmake.in
        "${PROJECT_BINARY_DIR}/VoxelSceneRuntimeConfig.cmake" INSTALL_DESTINATION "${pkg}")
    install(EXPORT VoxelSceneRuntimeTargets NAMESPACE vsgraysim:: DESTINATION "${pkg}")
    install(FILES "${PROJECT_BINARY_DIR}/VoxelSceneRuntimeConfig.cmake" DESTINATION "${pkg}")
endif()
