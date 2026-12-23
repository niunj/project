if(NOT TARGET vsgraysim_asset_runtime)
    add_subdirectory(../asset_runtime "${CMAKE_BINARY_DIR}/lib/asset_runtime")
endif()
get_filename_component(vsgraysim_public_include "${CMAKE_CURRENT_SOURCE_DIR}/../../include" ABSOLUTE)
if(NOT TARGET vsgraysim_scene_runtime)
    add_subdirectory(../scene_runtime "${CMAKE_BINARY_DIR}/lib/scene_runtime")
endif()
if(NOT TARGET vsgraysim_render_graph)
    add_subdirectory(../render_graph "${CMAKE_BINARY_DIR}/lib/render_graph")
endif()
add_library(vsgraysim_voxel_vulkan STATIC VoxelOpaqueCommands.cpp VoxelViewPlan.cpp
    VulkanDepthPyramid.cpp NativeFramePreview.cpp NativeVoxelRenderer.cpp
    NativeVoxelPresentation.cpp
    NativeDirectionalShadow.cpp NativeTemporalResolve.cpp NativeCloudShadow.cpp NativeShadowPages.cpp
    NativeGpuClusters.cpp NativeScreenLighting.cpp NativeOceanSky.cpp NativeOceanWakeField.cpp NativeCloudTemporal.cpp)
target_include_directories(vsgraysim_voxel_vulkan PUBLIC "$<BUILD_INTERFACE:${vsgraysim_public_include}>")
target_link_libraries(vsgraysim_voxel_vulkan PUBLIC vsgraysim::render_graph Vulkan::Vulkan vsgraysim::scene_runtime PRIVATE vsgraysim_vulkan_backend "$<BUILD_INTERFACE:vsgraysim_spatial>")
target_compile_features(vsgraysim_voxel_vulkan PUBLIC cxx_std_20)

find_program(native_voxel_glslang glslangValidator HINTS "${VULKAN_SDK}/bin" "$ENV{VULKAN_SDK}/bin"
    "${THIRD_PARTY_ROOT}/vulkan/1.3.296.0/x86_64/bin" REQUIRED)
include(NativeCloudSolver.cmake)
file(GLOB native_voxel_includes CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../shaders/viewport/native_voxel*.glsl")
foreach(shader IN ITEMS native_voxel.vert native_voxel.frag native_voxel_hybrid.frag native_voxel_sky.frag
    native_voxel_opaque.frag native_voxel_opaque_hybrid.frag
        native_voxel_shadow_ray.vert native_voxel_solid_shadow.frag native_voxel_visibility.frag native_voxel_mask.frag native_voxel_owner.frag
        native_voxel_shadow.vert native_voxel_shadow.frag native_voxel_transparent.frag
        native_voxel_cloud.frag native_voxel_exhaust.frag native_voxel_sea.frag native_voxel_sea_solid.frag
        native_voxel_ocean_spectrum.comp native_voxel_sea_reflection.comp native_voxel_sea_solid_reflection.comp
        native_voxel_sea.comp native_voxel_sea_solid.comp native_voxel_sea_publish.frag native_voxel_present.vert native_voxel_present.frag
        native_voxel_precipitation.vert native_voxel_precipitation.frag native_voxel_display.comp
        native_voxel_overlay.vert native_voxel_overlay.frag
        native_voxel_temporal16.comp native_voxel_temporal32.comp native_voxel_cloud_shadow.comp native_voxel_medium.comp native_voxel_published_light.comp native_voxel_cloud_backdrop.comp
        native_voxel_cloud_classify.comp native_voxel_cloud_integrate.comp
        native_voxel_cloud_trace.frag native_voxel_cloud_guide.frag native_voxel_cloud_guided.frag native_voxel_cloud_transport.comp native_voxel_cloud_diffusion.comp native_voxel_cloud_temporal16.comp native_voxel_cloud_temporal32.comp
        native_voxel_earth_queue.comp native_voxel_earth_demand.comp native_voxel_terrain_build.comp native_voxel_terrain_residency.comp native_voxel_chart_allocate.comp native_voxel_chart_publish.comp native_voxel_terrain_raster.comp native_voxel_spatial.comp native_voxel_clusters.comp native_voxel_world_density.comp native_voxel_world_exchange.comp native_voxel_world_radiance.comp native_voxel_screen16.comp native_voxel_screen32.comp native_voxel_ocean_sky.comp
        native_voxel_shallow.comp native_voxel_breaker_splat.comp native_voxel_breaker_density.comp native_voxel_ocean_wake.comp native_voxel_ocean_bounds.comp native_voxel_surface_queue.comp native_voxel_solid.comp native_voxel_solid_sun.comp native_voxel_solid_pane.comp native_voxel_solid_resolve.frag native_voxel_solid_edge.frag
        native_voxel_solid_edge.comp
        native_voxel_solid_hybrid.frag native_voxel_solid_deferred.comp native_voxel_solid_glass.frag native_voxel_probes.comp
        scene_depth_reduce.comp)
    set(input "${CMAKE_CURRENT_SOURCE_DIR}/../../shaders/viewport/${shader}")
    string(MAKE_C_IDENTIFIER "${shader}" identifier)
    set(variants "${identifier}")
    if(shader STREQUAL "native_voxel_opaque.frag" OR shader STREQUAL "native_voxel_opaque_hybrid.frag")
        list(APPEND variants "${identifier}_tiles")
    endif()
    if(shader STREQUAL "native_voxel_terrain_raster.comp")
        list(APPEND variants "${identifier}_nochart")
    endif()
    if(shader STREQUAL "native_voxel_cloud.frag")
        list(APPEND variants "${identifier}_backdrop")
    endif()
    if(shader STREQUAL "native_voxel_sky.frag")
        list(APPEND variants "${identifier}_hybrid")
    endif()
    if(shader MATCHES "^native_voxel_(solid|sea_solid|probes)[_.]")
        list(APPEND variants "${identifier}_banked")
    endif()
    if(shader STREQUAL "native_voxel_solid_edge.frag")
        list(APPEND variants "${identifier}_opaque" "${identifier}_opaque_banked")
    endif()
    if(shader STREQUAL "native_voxel_solid_edge.comp" OR shader STREQUAL "native_voxel_solid_deferred.comp")
        list(APPEND variants "${identifier}_hdr32" "${identifier}_hdr32_banked")
    endif()
    if(shader STREQUAL "native_voxel_solid.comp")
        list(APPEND variants "${identifier}_packet" "${identifier}_packet_banked")
    endif()
    if(shader STREQUAL "native_voxel_display.comp")
        list(APPEND variants "${identifier}_dual")
    endif()
    # PrimitiveID requires the optional Vulkan geometryShader feature, even
    # without a geometry stage. Keep a draw-only variant for mobile devices.
    if(shader MATCHES "^native_voxel(_opaque)?(_hybrid)?[.]frag$|^native_voxel_(mask|owner)[.]frag$")
        set(primitive_variants ${variants})
        list(TRANSFORM primitive_variants APPEND "_primitive")
        list(APPEND variants ${primitive_variants})
    endif()
    foreach(variant IN LISTS variants)
        set(definitions)
        if(variant STREQUAL "native_voxel_display_comp_dual")
            list(APPEND definitions -DNATIVE_DISPLAY_DUAL=1)
        endif()
        if(variant MATCHES "_primitive$")
            list(APPEND definitions -DNATIVE_PRIMITIVE_OWNER=1)
        endif()
        if(variant MATCHES "_tiles(_primitive)?$")
            list(APPEND definitions -DNATIVE_EARTH_IMAGES=16)
        endif()
        if(variant STREQUAL "native_voxel_terrain_raster_comp_nochart")
            list(APPEND definitions -DNATIVE_TERRAIN_NO_CHART=1)
        endif()
        if(variant STREQUAL "native_voxel_cloud_frag_backdrop")
            list(APPEND definitions -DNATIVE_CLOUD_BACKDROP=1)
        endif()
        if(variant MATCHES "_banked$")
            set(definitions -DNATIVE_SOLID_BANKED=1)
        endif()
        if(variant MATCHES "_packet")
            list(APPEND definitions -DNATIVE_RAY_PACKET=1)
        endif()
        if(variant MATCHES "_opaque(_banked)?$")
            list(APPEND definitions -DNATIVE_SOLID_EDGE_OPAQUE=1)
        endif()
        if(variant MATCHES "_hdr32(_banked)?$")
            list(APPEND definitions -DNATIVE_SOLID_EDGE_HDR32=1)
        endif()
        if(variant STREQUAL "native_voxel_sky_frag_hybrid")
            list(APPEND definitions -DNATIVE_HYBRID_LIGHTING=1)
        endif()
        # Keep exactly the same leaf/grass alpha code as the main pass.
        # Remove all colour-only expressions from its coverage specialization.
        if(shader STREQUAL "native_voxel_mask.frag")
            list(APPEND definitions -Os)
        endif()
        set(output "${CMAKE_CURRENT_BINARY_DIR}/${variant}.h")
        add_custom_command(OUTPUT "${output}"
            COMMAND "${native_voxel_glslang}" -V --target-env vulkan1.1 ${definitions} --vn "${variant}" -o "${output}" "${input}"
            DEPENDS "${input}" ${native_voxel_includes}
                "${CMAKE_CURRENT_SOURCE_DIR}/../../shaders/earth_atmosphere_optics.glsl"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../shaders/viewport/scene_color.glsl"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../shaders/viewport/scene_depth_trace.glsl"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../shaders/viewport/rain_water.glsl"
                "${CMAKE_CURRENT_SOURCE_DIR}/../../shaders/viewport/marine_water_radiance.glsl" VERBATIM)
        target_sources(vsgraysim_voxel_vulkan PRIVATE "${output}")
    endforeach()
endforeach()
target_include_directories(vsgraysim_voxel_vulkan PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

add_library(vsgraysim_native_earth_capture STATIC ../../tools/native_voxel_view.cpp)
if(NOT TARGET vsgraysim_landscape)
    add_subdirectory(../landscape_runtime "${CMAKE_BINARY_DIR}/lib/landscape_runtime")
endif()
target_link_libraries(vsgraysim_native_earth_capture PUBLIC vsgraysim_voxel_vulkan PRIVATE vsgraysim_landscape)
add_executable(vsgraysim_native_view ../../tools/native_voxel_view_main.cpp)
target_link_libraries(vsgraysim_native_view PRIVATE vsgraysim_native_earth_capture)

if(BUILD_TESTING)
    add_executable(sim_voxel_runtime_tests ../../tests/voxel_runtime_tests.cpp)
    target_link_libraries(sim_voxel_runtime_tests PRIVATE vsgraysim_spatial vsgraysim_voxel_vulkan vsgraysim_vulkan_backend)
    add_test(NAME voxel_runtime_jobs COMMAND sim_voxel_runtime_tests jobs)
    add_test(NAME voxel_runtime_frames COMMAND sim_voxel_runtime_tests frames)
    add_test(NAME voxel_runtime_material_tiles COMMAND sim_voxel_runtime_tests tiles)
    set_tests_properties(voxel_runtime_material_tiles PROPERTIES ENVIRONMENT "VSGRAYSIM_NATIVE_GPU_PASS_TIMINGS=1"
        FAIL_REGULAR_EXPRESSION "Validation Error:|SYNC-HAZARD-")
    add_test(NAME voxel_runtime_graph COMMAND sim_voxel_runtime_tests graph)
    add_test(NAME voxel_runtime_single_queue COMMAND sim_voxel_runtime_tests frames)
    set_tests_properties(voxel_runtime_single_queue PROPERTIES ENVIRONMENT "VSGRAYSIM_NATIVE_SINGLE_QUEUE=1")
    set_tests_properties(voxel_runtime_frames voxel_runtime_single_queue PROPERTIES SKIP_RETURN_CODE 77
        FAIL_REGULAR_EXPRESSION "Validation Error:|SYNC-HAZARD-")
    add_executable(sim_native_celestial_tests ../../tests/native_celestial_tests.cpp)
    target_link_libraries(sim_native_celestial_tests PRIVATE vsgraysim_voxel_vulkan)
    add_test(NAME render_native_celestial COMMAND sim_native_celestial_tests)
    add_executable(sim_native_weather_gpu_tests ../../tests/native_weather_gpu_tests.cpp)
    target_link_libraries(sim_native_weather_gpu_tests PRIVATE vsgraysim_voxel_vulkan)
    add_test(NAME render_native_weather_gpu COMMAND sim_native_weather_gpu_tests)
    add_test(NAME render_computed_views COMMAND sim_native_weather_gpu_tests --computed-views)
    set_tests_properties(render_computed_views PROPERTIES SKIP_RETURN_CODE 77
        FAIL_REGULAR_EXPRESSION "Validation Error:|SYNC-HAZARD-")
    set_tests_properties(render_native_weather_gpu PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(sim_native_voxel_lighting_tests ../../tests/native_voxel_lighting_tests.cpp)
    target_link_libraries(sim_native_voxel_lighting_tests PRIVATE vsgraysim_voxel_vulkan)
    add_test(NAME render_native_voxel_lighting COMMAND sim_native_voxel_lighting_tests)
    set_tests_properties(render_native_weather_gpu render_native_voxel_lighting PROPERTIES
        FAIL_REGULAR_EXPRESSION "Validation Error:|SYNC-HAZARD-")
    set_tests_properties(render_native_voxel_lighting PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(sim_native_voxel_query_tests ../../tests/native_voxel_query_tests.cpp)
    target_link_libraries(sim_native_voxel_query_tests PRIVATE vsgraysim_spatial vsgraysim_voxel_vulkan)
    add_test(NAME render_native_voxel_query COMMAND sim_native_voxel_query_tests)
    add_test(NAME render_dynamic_page_ipc COMMAND sim_native_voxel_query_tests --dynamic-ipc)
    add_test(NAME render_sharded_residency COMMAND sim_native_voxel_query_tests --sharded)
    set_tests_properties(render_dynamic_page_ipc render_sharded_residency PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300
        FAIL_REGULAR_EXPRESSION "Validation Error:|SYNC-HAZARD-")
    add_test(NAME render_native_voxel_query_gpu COMMAND sim_native_voxel_query_tests
        "${CMAKE_CURRENT_BINARY_DIR}/native-query-captures")
    set_tests_properties(render_native_voxel_query_gpu PROPERTIES SKIP_RETURN_CODE 77
        FAIL_REGULAR_EXPRESSION "Validation Error:|SYNC-HAZARD-")
endif()

if(NOT TARGET vsgraysim_earth_tiles)
    return()
endif()

target_compile_definitions(vsgraysim_native_earth_capture PRIVATE VSGRAYSIM_CAPTURE_EARTH_CATALOG=1)
target_link_libraries(vsgraysim_native_earth_capture PRIVATE vsgraysim_earth_tiles)
target_link_libraries(vsgraysim_native_earth_capture PRIVATE vsgraysim::terrain_stream)

if(VSGRAYSIM_RENDER_ONLY)
    return()
endif()

# Keep consumer linkage on the same Vulkan renderer as the product windows.
add_library(vsgraysim_rendering STATIC MaterialMipImages.cpp)
target_include_directories(vsgraysim_rendering PRIVATE "${PROJECT_SOURCE_DIR}/third_party/support/glm")
target_link_libraries(vsgraysim_rendering PUBLIC vsgraysim_voxel_vulkan vsgraysim_native_publication vsgraysim_voxel_scene_graph)

if(BUILD_TESTING)
    add_executable(sim_material_mips_tests ../../tests/material_mip_images_tests.cpp)
    target_include_directories(sim_material_mips_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(sim_material_mips_tests PRIVATE vsgraysim_rendering vsgraysim_simcore)
    add_test(NAME render_material_mips COMMAND sim_material_mips_tests)
endif()
