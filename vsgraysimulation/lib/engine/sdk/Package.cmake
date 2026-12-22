include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
set(api "${PROJECT_SOURCE_DIR}/include")
set(package_dir "${CMAKE_INSTALL_LIBDIR}/cmake/VoxelEngine")
add_library(voxel_engine SHARED sdk/WorldSession.cpp sdk/Viewport.cpp sdk/Simulation.cpp)
target_link_libraries(voxel_engine PRIVATE vsgraysim_engine_sdk vsgraysim_view_preparation vsgraysim_display_queue PUBLIC vsgraysim_landscape)
target_compile_features(voxel_engine PUBLIC cxx_std_20)
target_include_directories(voxel_engine PUBLIC "$<BUILD_INTERFACE:${api}>")
set_target_properties(voxel_engine PROPERTIES EXPORT_NAME Engine VERSION 1.0.0 SOVERSION 1
    BUILD_RPATH "${VSGRAYSIM_BASE_LIB_DIRS};${VSGRAYSIM_ENGINE_RPATH_DIRS}"
    INSTALL_RPATH "$ORIGIN;$ORIGIN/voxel-deps")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # GDAL/PROJ look up data separately from their shared libraries.
    set(gis_dir "${CMAKE_INSTALL_DATADIR}/VoxelEngine/gis")
    file(RELATIVE_PATH gis_relative "${CMAKE_INSTALL_FULL_LIBDIR}" "${CMAKE_INSTALL_FULL_DATADIR}/VoxelEngine/gis")
    target_compile_definitions(voxel_engine PRIVATE VOXEL_SDK_GIS_DIR="${gis_relative}")
    target_link_libraries(voxel_engine PRIVATE ${CMAKE_DL_LIBS})
    install(DIRECTORY "${VSGRAYSIM_BASE_ROOT}/share/proj" "${VSGRAYSIM_BASE_ROOT}/share/gdal"
            DESTINATION "${gis_dir}" COMPONENT VoxelEngine)
    target_link_options(voxel_engine PRIVATE "LINKER:--disable-new-dtags" "LINKER:-z,defs"
        "LINKER:--version-script=${CMAKE_CURRENT_LIST_DIR}/exports.map")
    set_property(TARGET voxel_engine APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_LIST_DIR}/exports.map")
endif()
add_library(VoxelEngine::Engine ALIAS voxel_engine)
add_library(VoxelEngine::Landscape ALIAS vsgraysim_landscape)
set(sdk_targets voxel_engine vsgraysim_procedural_world vsgraysim_landscape vsgraysim_nature_runtime vsgraysim_water_runtime)
foreach(part World Graphics Simulation Resources Science)
    add_library(voxel_sdk_${part} INTERFACE)
    target_link_libraries(voxel_sdk_${part} INTERFACE voxel_engine)
    set_target_properties(voxel_sdk_${part} PROPERTIES EXPORT_NAME ${part})
    add_library(VoxelEngine::${part} ALIAS voxel_sdk_${part})
    list(APPEND sdk_targets voxel_sdk_${part})
endforeach()
target_include_directories(voxel_sdk_Science INTERFACE
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib/scientific_runtime/include>")
install(FILES "${PROJECT_SOURCE_DIR}/lib/scientific_runtime/include/vsgraysim/engine/Science.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim/engine" COMPONENT VoxelEngine)
target_include_directories(voxel_sdk_Resources INTERFACE
    "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/lib/asset_runtime/include>")
install(TARGETS ${sdk_targets} EXPORT VoxelEngineTargets
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT VoxelEngine
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}" COMPONENT VoxelEngine
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT VoxelEngine
    INCLUDES DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(EXPORT VoxelEngineTargets NAMESPACE VoxelEngine:: DESTINATION "${package_dir}" COMPONENT VoxelEngine)
install(DIRECTORY "${api}/vsgraysim/compute" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim" COMPONENT VoxelEngine)
foreach(header Engine WorldSession Simulation ViewService Interaction ComputedResources ComputedFrame)
    install(FILES "${api}/vsgraysim/engine/${header}.h"
        DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim/engine" COMPONENT VoxelEngine)
endforeach()
install(FILES "${PROJECT_SOURCE_DIR}/lib/asset_runtime/include/vsgraysim/engine/Resources.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim/engine" COMPONENT VoxelEngine)
install(TARGETS voxel_resources RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" COMPONENT VoxelEngine)
install(DIRECTORY "${api}/vsgraysim/procedural_world" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim" COMPONENT VoxelEngine)
install(DIRECTORY "${api}/vsgraysim/water_runtime" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim" COMPONENT VoxelEngine)
install(FILES "${api}/vsgraysim/nature/Landscape.h" "${api}/vsgraysim/nature/SurfaceSystems.h" "${api}/vsgraysim/nature/EnvironmentSystems.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/vsgraysim/nature" COMPONENT VoxelEngine)
configure_package_config_file(sdk/VoxelEngineConfig.cmake.in "${CMAKE_CURRENT_BINARY_DIR}/VoxelEngineConfig.cmake"
    INSTALL_DESTINATION "${package_dir}")
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/VoxelEngineConfigVersion.cmake"
    VERSION 1.0.0 COMPATIBILITY SameMajorVersion)
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/VoxelEngineConfig.cmake" "${CMAKE_CURRENT_BINARY_DIR}/VoxelEngineConfigVersion.cmake"
    DESTINATION "${package_dir}" COMPONENT VoxelEngine)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Resolve against the build-tree RPATH, then keep only the locally
    # supplied dependencies. The OS loader, Vulkan loader and driver stay
    # on the host. Do not copy entire CUDA or GIS installations.
    install(CODE "
        file(GET_RUNTIME_DEPENDENCIES LIBRARIES \"$<TARGET_FILE:voxel_engine>\"
            RESOLVED_DEPENDENCIES_VAR deps
            POST_INCLUDE_REGEXES \"/third_party/\" \"/libcudart[.]so\"
            POST_EXCLUDE_REGEXES \".*\")
        foreach(dep IN LISTS deps)
            if(dep MATCHES \"/third_party/\" OR dep MATCHES \"/libcudart[.]so\")
                file(INSTALL DESTINATION \"\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}/voxel-deps\"
                     TYPE SHARED_LIBRARY FOLLOW_SYMLINK_CHAIN FILES \"\${dep}\")
            endif()
        endforeach()
    " COMPONENT VoxelEngine)
    install(DIRECTORY "${VSGRAYSIM_BASE_ROOT}/share/licenses/" DESTINATION "${CMAKE_INSTALL_DATADIR}/VoxelEngine/licenses" COMPONENT VoxelEngine)
    install(FILES "${PROJECT_SOURCE_DIR}/third_party/bullet/LICENSE.txt" DESTINATION "${CMAKE_INSTALL_DATADIR}/VoxelEngine/licenses" RENAME bullet.txt COMPONENT VoxelEngine)
    install(FILES "${PROJECT_SOURCE_DIR}/third_party/assimp/LICENSE" DESTINATION "${CMAKE_INSTALL_DATADIR}/VoxelEngine/licenses" RENAME assimp.txt COMPONENT VoxelEngine)
    install(FILES "${CUDAToolkit_LIBRARY_ROOT}/EULA.txt" DESTINATION "${CMAKE_INSTALL_DATADIR}/VoxelEngine/licenses" RENAME cuda.txt OPTIONAL COMPONENT VoxelEngine)
endif()
install(DIRECTORY tests/consumer/ DESTINATION "${CMAKE_INSTALL_DATADIR}/VoxelEngine/example" COMPONENT VoxelEngine)
install(FILES "${PROJECT_SOURCE_DIR}/docs/engine_distribution.md" DESTINATION "${CMAKE_INSTALL_DATADIR}/VoxelEngine" COMPONENT VoxelEngine)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(distribution "VoxelEngine-1.0.0-Linux-${CMAKE_SYSTEM_PROCESSOR}")
    set(stage "${CMAKE_CURRENT_BINARY_DIR}/package")
    add_custom_target(voxel_engine_package
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${stage}/${distribution}"
        COMMAND "${CMAKE_COMMAND}" --install "${CMAKE_BINARY_DIR}" --config "$<CONFIG>"
            --component VoxelEngine --prefix "${stage}/${distribution}"
        COMMAND "${CMAKE_COMMAND}" -E chdir "${stage}"
            "${CMAKE_COMMAND}" -E tar czf "${CMAKE_BINARY_DIR}/${distribution}.tar.gz" "${distribution}"
        DEPENDS voxel_engine voxel_resources voxel_science VERBATIM)
endif()
