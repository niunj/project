# Run after building voxel_engine_package.
# cmake -DARCHIVE=/path/to/VoxelEngine.tar.gz -DSDK_TEST_GPU=ON -P lib/engine/tests/check_package.cmake
cmake_minimum_required(VERSION 3.20)
if(NOT EXISTS "${ARCHIVE}")
    message(FATAL_ERROR "ARCHIVE must identify the SDK distribution")
endif()
get_filename_component(archive "${ARCHIVE}" ABSOLUTE)
get_filename_component(parent "${archive}" DIRECTORY)
string(RANDOM LENGTH 12 suffix)
set(work "${parent}/sdk-verification-${suffix}")
file(MAKE_DIRECTORY "${work}")
file(ARCHIVE_EXTRACT INPUT "${archive}" DESTINATION "${work}")
file(GLOB folders LIST_DIRECTORIES TRUE "${work}/VoxelEngine-*")
list(LENGTH folders count)
if(NOT count EQUAL 1)
    message(FATAL_ERROR "Expected exactly one SDK prefix")
endif()
set(prefix "${work}/relocated")
file(RENAME "${folders}" "${prefix}")
foreach(var CPLUS_INCLUDE_PATH CPATH LIBRARY_PATH LD_LIBRARY_PATH CMAKE_PREFIX_PATH VoxelEngine_DIR)
    unset(ENV{${var}})
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -S "${prefix}/share/VoxelEngine/example" -B "${work}/app"
    "-DCMAKE_PREFIX_PATH=${prefix}" "-DSDK_TEST_GPU=${SDK_TEST_GPU}" "-DSDK_TEST_TOPIC=${SDK_TEST_TOPIC}" -DCMAKE_FIND_USE_PACKAGE_REGISTRY=OFF
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${work}/app" --parallel 2 COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${CMAKE_CTEST_COMMAND}" --test-dir "${work}/app" --output-on-failure --no-tests=error
    COMMAND_ERROR_IS_FATAL ANY)
file(REMOVE_RECURSE "${work}")
