cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(VoxelFoundation LANGUAGES CXX)
    include(CTest)
endif()
if(NOT TARGET vsgraysim_spatial)
    add_subdirectory(../spatial "${CMAKE_BINARY_DIR}/lib/spatial")
endif()
if(NOT TARGET vsgraysim_task_runtime)
    add_subdirectory(../task_runtime "${CMAKE_BINARY_DIR}/lib/task_runtime")
endif()
# Compatibility facade. New clients should choose the narrowest target.

add_library(vsgraysim_foundation INTERFACE)
target_compile_features(vsgraysim_foundation INTERFACE cxx_std_17)
target_include_directories(vsgraysim_foundation INTERFACE "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../include>")
target_link_libraries(vsgraysim_foundation INTERFACE vsgraysim_task_runtime)
add_library(vsgraysim::foundation ALIAS vsgraysim_foundation)
if(BUILD_TESTING)
    add_executable(sim_foundation_tests ../../tests/foundation_tests.cpp)
    target_link_libraries(sim_foundation_tests PRIVATE vsgraysim::foundation)
    add_test(NAME foundation_contracts COMMAND sim_foundation_tests)
    set_tests_properties(foundation_contracts PROPERTIES TIMEOUT 15)
endif()

# Optional standalone SDK. A CPU-only consumer must not have to discover a
# graphics SDK in order to use math or a task pool.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR OR VOXEL_INSTALL_WITH_GPU_BACKEND OR VOXEL_INSTALL_FOUNDATION)
    include(GNUInstallDirs)
    if(NOT TARGET vsgraysim_asset_runtime)
        add_subdirectory(../asset_runtime "${CMAKE_BINARY_DIR}/lib/asset_runtime")
    endif()
    if(NOT TARGET vsgraysim_view_runtime)
        add_subdirectory(../view_runtime "${CMAKE_BINARY_DIR}/lib/view_runtime")
    endif()
    add_subdirectory(../voxel "${CMAKE_BINARY_DIR}/lib/voxel")
    add_subdirectory(../resource_scheduler "${CMAKE_BINARY_DIR}/lib/resource_scheduler")
    set_target_properties(vsgraysim_process_runtime PROPERTIES EXPORT_NAME process_runtime)
    set_target_properties(vsgraysim_resource_scheduler PROPERTIES EXPORT_NAME resource_scheduler)
    install(DIRECTORY "../process_runtime/include/vsgraysim/process" "../resource_scheduler/include/vsgraysim/scheduling"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim")
    include(CMakePackageConfigHelpers)
    set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/VoxelFoundation")
    set_target_properties(vsgraysim_base_core PROPERTIES EXPORT_NAME core)
    set_target_properties(vsgraysim_spatial PROPERTIES EXPORT_NAME spatial)
    set_target_properties(vsgraysim_task_runtime PROPERTIES EXPORT_NAME task_runtime)
    set_target_properties(vsgraysim_foundation PROPERTIES EXPORT_NAME foundation)
    install(TARGETS vsgraysim_view_runtime vsgraysim_asset_runtime vsgraysim_voxel vsgraysim_process_runtime vsgraysim_resource_scheduler vsgraysim_base_core vsgraysim_spatial vsgraysim_task_runtime vsgraysim_foundation
        EXPORT VoxelFoundationTargets INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
    foreach(module core spatial task_runtime voxel asset_runtime view_runtime)
        install(DIRECTORY "../${module}/include/vsgraysim/${module}"
            DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim")
    endforeach()
    install(DIRECTORY "../../include/vsgraysim/foundation" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim")
    # Keep the pinned math dependency private to consumers selecting Spatial.
    target_include_directories(vsgraysim_spatial SYSTEM INTERFACE
        "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim/vendor>")
    install(DIRECTORY "../../third_party/support/glm/glm"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim/vendor" PATTERN CMakeLists.txt EXCLUDE)
    install(FILES "../../third_party/support/glm/copying.txt"
        DESTINATION "${CMAKE_INSTALL_DATADIR}/licenses/VoxelFoundation" RENAME glm.txt)
    configure_package_config_file(VoxelFoundationConfig.cmake.in
        "${PROJECT_BINARY_DIR}/VoxelFoundationConfig.cmake" INSTALL_DESTINATION "${package_dir}")
    install(EXPORT VoxelFoundationTargets NAMESPACE vsgraysim:: DESTINATION "${package_dir}")
    install(FILES "${PROJECT_BINARY_DIR}/VoxelFoundationConfig.cmake" DESTINATION "${package_dir}")
endif()
