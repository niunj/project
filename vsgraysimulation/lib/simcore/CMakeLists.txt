if(NOT TARGET vsgraysim_spatial)
    add_subdirectory(../spatial "${CMAKE_BINARY_DIR}/lib/spatial")
endif()
add_library(vsgraysim_simcore INTERFACE)
target_include_directories(vsgraysim_simcore INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(vsgraysim_simcore INTERFACE cxx_std_17)

target_link_libraries(vsgraysim_simcore INTERFACE vsgraysim_spatial)

if(BUILD_TESTING)
    # Compile against only the public simulation headers and GLM. A leaked
    # implementation include must fail even when the GUI build has VSG.
    add_executable(sim_native_kernel_tests ../../tests/native_simcore_tests.cpp)
    target_link_libraries(sim_native_kernel_tests PRIVATE vsgraysim_simcore)
    add_test(NAME native_simcore_contracts COMMAND sim_native_kernel_tests)
endif()
