include("${CMAKE_CURRENT_LIST_DIR}/../lib/adapters/Dependencies.cmake")
add_library(vsgraysim_physics STATIC
    lib/platform/PlatformPhysicsBridge.cpp
    src/layer0_phys/AtmosphereModel.cpp src/layer0_phys/CrossInductionRules.cpp
    src/layer0_phys/PhysParamManager.cpp src/layer0_phys/PhysicsEngine.cpp)
target_include_directories(vsgraysim_physics PUBLIC include PRIVATE ${JSON_INCLUDE_DIR})
target_link_libraries(vsgraysim_physics PUBLIC vsgraysim_simcore PRIVATE spdlog::spdlog)
voxel_use_adapter(vsgraysim_physics bullet)

if(BUILD_TESTING)
    add_executable(sim_native_physics_tests tests/native_physics_tests.cpp)
    target_link_libraries(sim_native_physics_tests PRIVATE vsgraysim_physics vsgraysim_obj_mesh)
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/physics-quad.obj"
        "v 0 0 0\nv 2 0 0\nv 0 0 2\nv 2 0 2\nusemtl ground\nf 1 3 2\nusemtl edge\nf 2 3 4\n")
    add_test(NAME native_physics_contracts COMMAND sim_native_physics_tests "${CMAKE_CURRENT_BINARY_DIR}/physics-quad.obj")
endif()
