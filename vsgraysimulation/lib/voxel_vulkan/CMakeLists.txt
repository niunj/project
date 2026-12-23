cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(VoxelGpuBackend LANGUAGES CXX)
    include(CTest)
    find_package(Vulkan REQUIRED)
    set(VOXEL_INSTALL_WITH_GPU_BACKEND ON)
endif()
if(NOT TARGET vsgraysim_asset_runtime)
    add_subdirectory(../asset_runtime "${CMAKE_BINARY_DIR}/lib/asset_runtime")
endif()
if(NOT TARGET vsgraysim_foundation)
    add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../foundation" "${CMAKE_BINARY_DIR}/lib/foundation")
endif()
find_package(Threads REQUIRED)
if(NOT TARGET vsgraysim_compute_resource)
    add_subdirectory(../compute_resource "${CMAKE_BINARY_DIR}/lib/compute_resource")
endif()
add_library(vsgraysim_vulkan_backend STATIC
    tasks/GpuDevices.cpp tasks/GpuTaskRuntime.cpp
    GpuComputedResourcePool.cpp GpuComputeHub.cpp GpuCacheLedger.cpp GpuProductChannel.cpp GpuProductImage.cpp GpuSharedPage.cpp GpuPageExchange.cpp ExternalDisplayBuffer.cpp SharedViewport.cpp VoxelFrameContext.cpp VoxelDeviceContext.cpp VoxelGpuAllocator.cpp
    VulkanRayScene.cpp VulkanPipelineCache.cpp VulkanComputeDispatch.cpp VulkanPlatform.cpp VulkanSceneDevice.cpp VulkanGraphicsPipeline.cpp VulkanFullscreenPass.cpp)
get_filename_component(vulkan_backend_public_include "${CMAKE_CURRENT_SOURCE_DIR}/../../include" ABSOLUTE)
target_include_directories(vsgraysim_vulkan_backend
    PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}>" "$<BUILD_INTERFACE:${vulkan_backend_public_include}>")
target_link_libraries(vsgraysim_vulkan_backend PUBLIC Vulkan::Vulkan vsgraysim_base_core vsgraysim::asset_runtime PRIVATE vsgraysim_task_runtime)
add_library(vsgraysim::gpu_backend ALIAS vsgraysim_vulkan_backend)
target_compile_features(vsgraysim_vulkan_backend PUBLIC cxx_std_20)
target_link_libraries(vsgraysim_vulkan_backend PUBLIC "$<BUILD_INTERFACE:vsgraysim_compute_resource>")
set_target_properties(vsgraysim_vulkan_backend PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(BUILD_TESTING)
    add_executable(sim_gpu_computed_tests tests/computed.cpp)
    target_link_libraries(sim_gpu_computed_tests PRIVATE vsgraysim::gpu_backend Threads::Threads)
    add_test(NAME gpu_computed_pool COMMAND sim_gpu_computed_tests)
endif()

if(BUILD_TESTING AND UNIX)
    # Exercise invalid driver blobs and failed creation without a physical GPU.
    add_executable(sim_vulkan_pipeline_cache_tests
        ../../tests/vulkan_pipeline_cache_tests.cpp VulkanPipelineCache.cpp)
    target_compile_features(sim_vulkan_pipeline_cache_tests PRIVATE cxx_std_20)
    target_include_directories(sim_vulkan_pipeline_cache_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}" ${Vulkan_INCLUDE_DIRS})
    target_link_libraries(sim_vulkan_pipeline_cache_tests PRIVATE vsgraysim_task_runtime)
    add_test(NAME vulkan_pipeline_cache COMMAND sim_vulkan_pipeline_cache_tests)
endif()

if(BUILD_TESTING AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(sim_compute_ledger_tests tests/ledger.cpp)
    target_link_libraries(sim_compute_ledger_tests PRIVATE vsgraysim::gpu_backend)
    add_test(NAME gpu_compute_ledger COMMAND sim_compute_ledger_tests)
    add_executable(sim_gpu_backend_contracts tests/contracts.cpp)
    target_link_libraries(sim_gpu_backend_contracts PRIVATE vsgraysim::gpu_backend)
    add_test(NAME p3_gpu_backend COMMAND sim_gpu_backend_contracts)
    add_test(NAME p3_gpu_external_pages COMMAND sim_gpu_backend_contracts --ipc)
    set_tests_properties(p3_gpu_external_pages PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77)
endif()


# A standalone GPU SDK installs the CPU foundation next to a separate
# package. A CPU-only consumer never needs find_package(Vulkan).
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(GNUInstallDirs)
    include(CMakePackageConfigHelpers)
    install(DIRECTORY ../../include/vsgraysim/compute DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim")
    set(pkg "${CMAKE_INSTALL_LIBDIR}/cmake/VoxelGpuBackend")
    set_target_properties(vsgraysim_vulkan_backend PROPERTIES EXPORT_NAME gpu_backend)
    install(TARGETS vsgraysim_vulkan_backend EXPORT VoxelGpuBackendTargets
        INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}" "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim/gpu_backend")
    install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim/gpu_backend"
        FILES_MATCHING PATTERN "*.h" PATTERN "tests" EXCLUDE)
    install(FILES ../../include/vsgraysim/render/VulkanPlatform.h
        ../../include/vsgraysim/render/VulkanSceneDevice.h ../../include/vsgraysim/render/ExternalDisplayBuffer.h
        ../../include/vsgraysim/render/SharedViewport.h ../../include/vsgraysim/render/NativeVoxelPresentation.h
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim/render")
    configure_package_config_file(VoxelGpuBackendConfig.cmake.in
        "${PROJECT_BINARY_DIR}/VoxelGpuBackendConfig.cmake" INSTALL_DESTINATION "${pkg}")
    install(EXPORT VoxelGpuBackendTargets NAMESPACE vsgraysim:: DESTINATION "${pkg}")
    install(FILES "${PROJECT_BINARY_DIR}/VoxelGpuBackendConfig.cmake" DESTINATION "${pkg}")
endif()
