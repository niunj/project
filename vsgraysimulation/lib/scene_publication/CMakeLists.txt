# Adapt domain snapshots to immutable scene pages, independently of Vulkan.
add_library(vsgraysim_native_publication STATIC NativeVoxelPublication.cpp NativeSolidPublication.cpp NativeEarthViewSession.cpp NativeRadioOverlay.cpp
    NativeModelPublication.cpp WorldSurfaceBinding.cpp)
target_include_directories(vsgraysim_native_publication PUBLIC "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(vsgraysim_native_publication PUBLIC vsgraysim::scene_runtime vsgraysim::terrain_stream vsgraysim_voxel_domain
    PRIVATE vsgraysim_solid_compiler vsgraysim_asset_pages vsgraysim_meshoptimizer)
target_compile_features(vsgraysim_native_publication PUBLIC cxx_std_20)

add_library(vsgraysim::scene_publication ALIAS vsgraysim_native_publication)

if(BUILD_TESTING)
    add_executable(sim_native_foliage_tests ../../tests/native_foliage_tests.cpp)
    target_link_libraries(sim_native_foliage_tests PRIVATE vsgraysim_native_publication)
    add_test(NAME render_native_foliage COMMAND sim_native_foliage_tests)
    add_executable(sim_native_asset_runtime_tests ../../tests/native_asset_runtime_tests.cpp)
    target_link_libraries(sim_native_asset_runtime_tests PRIVATE vsgraysim_native_publication)
    add_test(NAME native_asset_runtime COMMAND sim_native_asset_runtime_tests)
    add_executable(sim_native_solid_publication_tests ../../tests/native_solid_publication_tests.cpp)
    target_link_libraries(sim_native_solid_publication_tests PRIVATE vsgraysim_native_publication)
    add_test(NAME render_native_solid_publication COMMAND sim_native_solid_publication_tests)
endif()
