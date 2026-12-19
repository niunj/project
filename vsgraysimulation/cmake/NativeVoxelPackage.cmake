include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

# Catch accidental configuration of product adapters in the native-only graph.
foreach(adapter IN ITEMS vsg::vsg vsgXchange::vsgXchange vsgImGui::vsgImGui rocky::rocky
    GDAL::GDAL CUDA::cudart)
    if(TARGET "${adapter}")
        message(FATAL_ERROR "Native renderer build contains a product adapter: ${adapter}")
    endif()
endforeach()

if(TARGET Qt6::Core AND NOT VSGRAYSIM_NATIVE_QT)
    message(FATAL_ERROR "Unexpected Qt dependency in headless build")
endif()

set_target_properties(vsgraysim_voxel_vulkan PROPERTIES EXPORT_NAME renderer)
set_target_properties(vsgraysim_voxel_query PROPERTIES EXPORT_NAME query)
set_target_properties(vsgraysim_vulkan_backend PROPERTIES EXPORT_NAME backend)
set_target_properties(vsgraysim_foundation PROPERTIES EXPORT_NAME foundation)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/vsgraysim/foundation"
    "${PROJECT_SOURCE_DIR}/include/vsgraysim/scene_runtime"
    "${PROJECT_SOURCE_DIR}/include/vsgraysim/water_runtime" "${PROJECT_SOURCE_DIR}/include/vsgraysim/terrain_runtime"
    "${PROJECT_SOURCE_DIR}/include/vsgraysim/vegetation_runtime"
    "${PROJECT_SOURCE_DIR}/include/vsgraysim/nature"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim")
set_target_properties(vsgraysim_base_core PROPERTIES EXPORT_NAME core)
set_target_properties(vsgraysim_task_runtime PROPERTIES EXPORT_NAME task_runtime)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/lib/asset_runtime/include/vsgraysim/asset_runtime"
    "${PROJECT_SOURCE_DIR}/lib/core/include/vsgraysim/core"
    "${PROJECT_SOURCE_DIR}/lib/task_runtime/include/vsgraysim/task_runtime"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim")
install(DIRECTORY "${PROJECT_SOURCE_DIR}/lib/view_runtime/include/vsgraysim/view_runtime" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim")
install(TARGETS vsgraysim_terrain_runtime vsgraysim_vegetation_runtime vsgraysim_nature_runtime vsgraysim_water_runtime vsgraysim_scene_runtime vsgraysim_view_runtime vsgraysim_render_graph vsgraysim_asset_runtime vsgraysim_base_core vsgraysim_task_runtime vsgraysim_foundation vsgraysim_voxel_vulkan vsgraysim_voxel_query vsgraysim_vulkan_backend
    EXPORT VsgrayVoxelTargets
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(TARGETS vsgraysim_native_view RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
install(FILES "${PROJECT_SOURCE_DIR}/LICENSES/rocky-mit.txt"
    DESTINATION "${CMAKE_INSTALL_DATAROOTDIR}/licenses/VsgrayVoxel")

file(GLOB native_headers CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/include/vsgraysim/render/Native*.h")
install(FILES ${native_headers}
    "${PROJECT_SOURCE_DIR}/include/vsgraysim/render/VoxelTaskScheduler.h"
    "${PROJECT_SOURCE_DIR}/include/vsgraysim/render/FrameGraph.h"
    "${PROJECT_SOURCE_DIR}/include/vsgraysim/render/FrameImagePlan.h"
    "${PROJECT_SOURCE_DIR}/include/vsgraysim/render/VulkanFrameSubmission.h"
    "${PROJECT_SOURCE_DIR}/include/vsgraysim/render/VoxelDrawRange.h"
    "${PROJECT_SOURCE_DIR}/include/vsgraysim/render/VulkanPlatform.h"
    "${PROJECT_SOURCE_DIR}/include/vsgraysim/render/VulkanSceneDevice.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim/render")

set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/VsgrayVoxel")
configure_package_config_file("${PROJECT_SOURCE_DIR}/cmake/VsgrayVoxelConfig.cmake.in"
    "${PROJECT_BINARY_DIR}/VsgrayVoxelConfig.cmake" INSTALL_DESTINATION "${package_dir}")
install(EXPORT VsgrayVoxelTargets NAMESPACE VsgrayVoxel:: DESTINATION "${package_dir}")
install(FILES "${PROJECT_BINARY_DIR}/VsgrayVoxelConfig.cmake" DESTINATION "${package_dir}")
