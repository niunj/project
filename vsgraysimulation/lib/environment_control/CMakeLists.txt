cmake_minimum_required(VERSION 3.22)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(vsgraysim_environment_control LANGUAGES CXX)
    include(CTest)
endif()
get_filename_component(environment_repo "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
add_library(vsgraysim_environment_control INTERFACE)
target_compile_features(vsgraysim_environment_control INTERFACE cxx_std_17)
target_include_directories(vsgraysim_environment_control INTERFACE
    "${environment_repo}/include" "${environment_repo}/third_party/support/json/include")
# SceneWeather.cpp already belongs to the product domain library. Only the
# isolated contract tests compile it here; do not add a duplicate product copy.
if(BUILD_TESTING AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    add_library(environment_adapter_headers OBJECT "${environment_repo}/tests/environment_adapter_compile.cpp")
    target_link_libraries(environment_adapter_headers PRIVATE vsgraysim_environment_control)
    target_compile_features(environment_adapter_headers PRIVATE cxx_std_20)
    add_subdirectory(../simcore simcore)
    target_link_libraries(environment_adapter_headers PRIVATE vsgraysim_simcore)
    add_executable(environment_control_tests
        "${environment_repo}/tests/environment_control_tests.cpp"
        "${environment_repo}/src/earth/SceneWeather.cpp")
    target_link_libraries(environment_control_tests PRIVATE vsgraysim_environment_control)
    add_test(NAME environment_control_contracts COMMAND environment_control_tests
        "${environment_repo}/models/Terrain/Regions/kaikoura/semantic/detail.vscene.json")
endif()
