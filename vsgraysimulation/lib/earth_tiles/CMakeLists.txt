# CPU tile I/O supplies immutable native tiles. No viewer, graphics API or physics.
get_filename_component(root "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
find_package(Threads REQUIRED)
add_library(vsgraysim_earth_tiles STATIC
    "${root}/src/earth/EarthSourcePaths.cpp" "${root}/src/earth/NativeEarthTileSource.cpp")
target_include_directories(vsgraysim_earth_tiles PUBLIC "${root}/include" "${root}/third_party/support/json/include")
target_compile_features(vsgraysim_earth_tiles PRIVATE cxx_std_20)
target_link_libraries(vsgraysim_earth_tiles PRIVATE vsgraysim_task_runtime)
set_target_properties(vsgraysim_earth_tiles PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(VSGRAYSIM_EARTH_PRODUCT_ADAPTERS OR VSGRAYSIM_NATIVE_EARTH)
    target_compile_definitions(vsgraysim_earth_tiles PRIVATE VSGRAYSIM_EARTH_RASTER=1
        VSGRAYSIM_PROJ_DATA_PATH="${VSGRAYSIM_BASE_ROOT}/share/proj"
        VSGRAYSIM_GDAL_DATA_PATH="${VSGRAYSIM_BASE_ROOT}/share/gdal")
    include("${CMAKE_CURRENT_SOURCE_DIR}/../adapters/Dependencies.cmake")
    voxel_use_adapter(vsgraysim_earth_tiles raster)
else()
    target_compile_definitions(vsgraysim_earth_tiles PRIVATE VSGRAYSIM_EARTH_RASTER=0)
endif()

add_library(vsgraysim_orbital_geometry STATIC OrbitalGeometry.cpp)
target_compile_features(vsgraysim_orbital_geometry PUBLIC cxx_std_17)
target_include_directories(vsgraysim_orbital_geometry PUBLIC "${root}/include")
target_link_libraries(vsgraysim_orbital_geometry PUBLIC vsgraysim_spatial)
set_target_properties(vsgraysim_orbital_geometry PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(BUILD_TESTING)
    add_executable(sim_orbital_geometry_tests "${root}/tests/native_orbital_geometry.cpp")
    target_link_libraries(sim_orbital_geometry_tests PRIVATE vsgraysim_orbital_geometry)
    add_test(NAME native_orbital_geometry COMMAND sim_orbital_geometry_tests)
endif()
