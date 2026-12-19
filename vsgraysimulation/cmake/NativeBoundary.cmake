# Do not let an Earth subproject or a package discovery silently restore VSG.
if(DEFINED VSGRAYSIM_ENABLE_VSG AND NOT VSGRAYSIM_ENABLE_VSG)
    foreach(target vsg vsg::vsg vsgraysim_objloader voxel_legacy_reader voxel_node_fixture)
        if(TARGET "${target}")
            message(FATAL_ERROR "Unexpected legacy target in native configuration: ${target}")
        endif()
    endforeach()
endif()

# Check direct and transitive target edges including static LINK_ONLY edges.
# An unused static archive can disappear from nm output, so check both.
function(vsgraysim_check_native_target target chain)
    if("${target}" IN_LIST chain)
        return()
    endif()
    # The same libraries occur under every host and under many static
    # LINK_ONLY edges. Validate each real target once per configure.
    get_target_property(real "${target}" ALIASED_TARGET)
    if(real)
        set(target "${real}")
    endif()
    get_property(checked TARGET "${target}" PROPERTY VSGRAYSIM_NATIVE_CHECKED)
    if(checked)
        return()
    endif()
    set_property(TARGET "${target}" PROPERTY VSGRAYSIM_NATIVE_CHECKED TRUE)
    list(APPEND chain "${target}")
    foreach(property LINK_LIBRARIES INTERFACE_LINK_LIBRARIES INCLUDE_DIRECTORIES INTERFACE_INCLUDE_DIRECTORIES)
        get_target_property(entries "${target}" "${property}")
        foreach(entry IN LISTS entries)
            if(entry MATCHES "(^|[/:>])(lib)?(vsg|vsgImGui|vsgXchange|rocky)([/:>.]|$)")
                message(FATAL_ERROR "Legacy dependency in native target chain ${chain} via ${entry}")
            endif()
            if(property MATCHES "LINK_LIBRARIES")
                string(REGEX REPLACE "^\\$<(LINK_ONLY|BUILD_INTERFACE):([^>]+)>$" "\\2" edge "${entry}")
                if(TARGET "${edge}" AND edge MATCHES "^vsgraysim(_|::)")
                    vsgraysim_check_native_target("${edge}" "${chain}")
                endif()
            endif()
        endforeach()
    endforeach()
endfunction()

foreach(root_target vsgraysim_asset_runtime vsgraysim_voxel vsgraysim_engine_sdk vsgraysim_engine_view vsgraysim_engine_video vsgraysim_core vsgraysim_rendering vsgraysim_qt_voxel_output sim_voxel_earth_sensor_tests sim_native_spectral_output_tests vsgraysim_qt_spectral vsgraysim_view_environment vsgraysim_native_receiver vsgraysim_receiver_kernels vsgraysim_web_view vsgraysim_sim_service vsgraysim_simulation_scene sim_native_scene_builder_tests vsgraysim_sensor_model vsgraysim_sensor_scene sim_native_sensor_scene_tests
        vsgraysim_editable_terrain sim_native_editable_terrain_tests vsgraysim_spectral_sky vsgraysim_qt_earth_execution sim_native_qt_earth_tests sim_native_voxel_domain_tests vsgraysim_acoustics sim_native_model_studio_tests vsgraysim_native_model_studio vsgraysim_voxel_domain vsgraysim_terrain_debris vsgraysim_native_publication vsgraysim_radio_scene voxel_scene voxel_target_sim vsgraysim_native_export
        sim_earth_voxel_physics_tests sim_earth_voxel_debris_tests sim_voxel_ocean_tests sim_native_solid_publication_tests
        vsgraysim_clock vsgraysim_broker sim_native_project_tests sim_kernel_tests sim_subscription_lease_tests sim_flight_link_tests
        vsgraysim_project vsgraysim_platform sim_flight_execution_tests sim_numeric_tests vsgraysim_ray_dispatch sim_native_sensor_vulkan vsgraysim_vulkan_backend vsgraysim_sensor_vulkan vsgraysim_solid_compiler vsgraysim_product_dispatch vsgraysim_model_bake vsgraysim_asset_pages vsgraysim_asset_stream sim_native_kernel_tests vsgraysim_orbital_geometry sim_orbital_geometry_tests vsgraysim_obj_mesh sim_native_physics_tests vsgraysim_physics vsgraysim_imgui vsgraysim_qt_imgui vsgraysim_native_cloud_solver vsgraysim_cloud_publication vsgraysim_cloud_publication_test vsgraysim_native_cloud_test vsgraysim_native_view vsgraysim_earth vsgraysim_launcher vsgraysim_model_pages)
    if(TARGET "${root_target}")
        vsgraysim_check_native_target("${root_target}" "")
        if(BUILD_TESTING AND CMAKE_NM AND UNIX)
            add_test(NAME native_boundary_${root_target} COMMAND "${CMAKE_COMMAND}"
                "-DNM=${CMAKE_NM}" "-DBINARY=$<TARGET_FILE:${root_target}>"
                -P "${CMAKE_CURRENT_LIST_DIR}/CheckNativeSymbols.cmake")
        endif()
    endif()
endforeach()

# Explicit release gate. Inspect every product, including static linkage.
# Do not let a renderer-only or GUI-only configuration pass for a full build.
if(UNIX AND CMAKE_NM AND NOT VSGRAYSIM_RENDER_ONLY AND NOT VSGRAYSIM_PHYSICS_ONLY)
    set(_products vsgraysim_scene_designer vsgraysim_sim_control vsgraysim_control vsgraysim_sim_service)
    set(_checks)
    set(_available)
    foreach(product IN LISTS _products)
        if(TARGET "${product}")
            vsgraysim_check_native_target("${product}" "")
            if(BUILD_TESTING)
                add_test(NAME retired_adapters_${product} COMMAND "${CMAKE_COMMAND}"
                    "-DSOURCE_ROOT=${PROJECT_SOURCE_DIR}" "-DNM=${CMAKE_NM}" "-DBINARY=$<TARGET_FILE:${product}>"
                    -P "${CMAKE_CURRENT_LIST_DIR}/CheckRetiredAdapters.cmake")
            endif()
            list(APPEND _available "${product}")
            list(APPEND _checks "-D${product}=$<TARGET_FILE:${product}>")
        endif()
    endforeach()
    add_custom_target(check_product_native_boundary
        COMMAND "${CMAKE_COMMAND}" "-DNM=${CMAKE_NM}" "-DPRODUCTS=${_products}" ${_checks}
                -P "${CMAKE_CURRENT_LIST_DIR}/CheckProductSymbols.cmake"
        DEPENDS ${_available}
        VERBATIM)
endif()

# This narrower regression check does not replace check_product_native_boundary.
if(UNIX AND CMAKE_NM AND BUILD_TESTING)
    # Reject VSG references in the simulation archive itself, including
    # undefined symbols. The final binaries must also pass the product gate.
    if(TARGET vsgraysim_runtime)
        add_test(NAME simulation_archive_native_symbols COMMAND "${CMAKE_COMMAND}"
            "-DNM=${CMAKE_NM}" "-DBINARY=$<TARGET_FILE:vsgraysim_runtime>"
            -P "${CMAKE_CURRENT_LIST_DIR}/CheckNativeSymbols.cmake")
    endif()
    foreach(runtime IN ITEMS vsgraysim_runtime vsgraysim_sim_service)
        if(TARGET "${runtime}")
            add_test(NAME headless_boundary_${runtime} COMMAND "${CMAKE_COMMAND}"
                "-DNM=${CMAKE_NM}" "-DBINARY=$<TARGET_FILE:${runtime}>"
                -P "${CMAKE_CURRENT_LIST_DIR}/CheckHeadlessSymbols.cmake")
        endif()
    endforeach()
endif()

# Retain the named publication archive check for CI alongside the transitive
# dependency and native symbol checks above.
if(TARGET vsgraysim_native_publication AND BUILD_TESTING AND CMAKE_NM AND UNIX)
    add_test(NAME publication_archive_symbols COMMAND "${CMAKE_COMMAND}"
        "-DNM=${CMAKE_NM}" "-DBINARY=$<TARGET_FILE:vsgraysim_native_publication>"
        -P "${CMAKE_CURRENT_LIST_DIR}/CheckNativeSymbols.cmake")
endif()

# The host still records a compatibility graph. No graphics, ray or compute
# pass may delegate binding or pipeline creation to that graph.
if(UNIX AND CMAKE_NM AND BUILD_TESTING AND TARGET vsgraysim_rocky_env)
    add_test(NAME sensor_device_compute_boundary COMMAND "${CMAKE_COMMAND}"
        "-DNM=${CMAKE_NM}" "-DBINARY=$<TARGET_FILE:vsgraysim_rocky_env>" "-DNATIVE=$<TARGET_FILE:vsgraysim_sensor_vulkan>"
        -P "${CMAKE_CURRENT_LIST_DIR}/CheckSensorDevice.cmake")
endif()
