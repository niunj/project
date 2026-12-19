add_library(vsgraysim_view_preparation STATIC cpu/ViewPreparation.cpp)
target_link_libraries(vsgraysim_view_preparation PUBLIC vsgraysim_native_publication)
target_compile_features(vsgraysim_view_preparation PUBLIC cxx_std_20)
set_target_properties(vsgraysim_view_preparation PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(vsgraysim_display_queue STATIC gpu/DisplayQueue.cpp)
target_link_libraries(vsgraysim_display_queue PRIVATE vsgraysim_voxel_vulkan)
target_compile_features(vsgraysim_display_queue PRIVATE cxx_std_20)
set_target_properties(vsgraysim_display_queue PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(vsgraysim_engine_view STATIC ViewService.cpp OffscreenQueue.cpp)
target_link_libraries(vsgraysim_engine_view PUBLIC vsgraysim_voxel_vulkan vsgraysim_native_publication vsgraysim::view_runtime)
add_library(vsgraysim::view ALIAS vsgraysim_engine_view)

add_library(vsgraysim_engine_sdk STATIC World.cpp Runtime.cpp Equipment.cpp)
target_link_libraries(vsgraysim_engine_sdk PUBLIC vsgraysim_engine_view vsgraysim_runtime)
target_compile_features(vsgraysim_engine_sdk PUBLIC cxx_std_20)
add_library(vsgraysim::engine ALIAS vsgraysim_engine_sdk)

add_library(vsgraysim_engine_video STATIC NvencAvc.cpp)
target_compile_features(vsgraysim_engine_video PUBLIC cxx_std_20)
target_include_directories(vsgraysim_engine_video PUBLIC "${PROJECT_SOURCE_DIR}/include"
    PRIVATE "${PROJECT_SOURCE_DIR}/third_party/nv-codec-headers")
target_link_libraries(vsgraysim_engine_video PUBLIC vsgraysim_base_core PRIVATE CUDA::cuda_driver ${CMAKE_DL_LIBS})
add_library(vsgraysim::video ALIAS vsgraysim_engine_video)

# Installed API is intentionally separated from the in-tree host adapters.
if(NOT TARGET vsgraysim_landscape)
    add_subdirectory(../landscape_runtime "${CMAKE_BINARY_DIR}/lib/landscape_runtime")
endif()
include(sdk/Package.cmake)
