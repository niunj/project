add_library(vsgraysim_cloud_publication STATIC LocalCloudField.cpp)
target_link_libraries(vsgraysim_cloud_publication PRIVATE vsgraysim_native_cloud_solver vsgraysim::asset_runtime Qt6::Core)
target_include_directories(vsgraysim_cloud_publication PUBLIC "${PROJECT_SOURCE_DIR}/include" "${PROJECT_SOURCE_DIR}/third_party/support/json/include")
if(BUILD_TESTING)
    add_executable(vsgraysim_cloud_publication_test ../tests/native_cloud_publication.cpp)
    target_link_libraries(vsgraysim_cloud_publication_test PRIVATE vsgraysim_cloud_publication Qt6::Core)
    add_test(NAME native_cloud_publication COMMAND vsgraysim_cloud_publication_test)
endif()

add_library(vsgraysim_engine_worker STATIC SimulationEngineWorker.cpp ServiceProducts.cpp BrowserEarthSurface.cpp)
target_include_directories(vsgraysim_engine_worker PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(vsgraysim_engine_worker PUBLIC vsgraysim_engine_sdk PRIVATE vsgraysim_cloud_publication Qt6::Core Qt6::Gui)
target_link_libraries(vsgraysim_engine_worker PRIVATE vsgraysim_deployment_adapter)
target_include_directories(vsgraysim_engine_worker SYSTEM PUBLIC "${PROJECT_SOURCE_DIR}/third_party/support/glm")

if(VSGRAYSIM_BUILD_SERVICE)
    if(NOT TARGET vsgraysim_resource_scheduler)
        add_subdirectory("../lib/resource_scheduler" "${CMAKE_BINARY_DIR}/lib/resource_scheduler")
    endif()
    find_package(Qt6 6.12 REQUIRED COMPONENTS HttpServer)
    add_executable(vsgraysim_sim_service main.cpp SimulationService.cpp WebWorkspace.cpp ModelLibrary.cpp)
    target_link_libraries(vsgraysim_sim_service PRIVATE vsgraysim::gpu_backend vsgraysim::resource_scheduler vsgraysim_engine_worker vsgraysim_radio_products Qt6::HttpServer Qt6::Network scene_deployment)
    target_compile_features(vsgraysim_sim_service PRIVATE cxx_std_20)
    target_compile_definitions(vsgraysim_sim_service PRIVATE QT_NO_KEYWORDS)
    set_target_properties(vsgraysim_sim_service PROPERTIES
        BUILD_RPATH "${VSGRAYSIM_GUI_RPATH_DIRS}"
        INSTALL_RPATH "$ORIGIN;$ORIGIN/../lib;${VSGRAYSIM_GUI_RPATH_DIRS}")
    target_link_options(vsgraysim_sim_service PRIVATE "-Wl,--disable-new-dtags")
    add_dependencies(vsgraysim_sim_service vsgraysim_assets voxel_scene)
endif()

if(TARGET vsgraysim_sim_service)
    option(VSGRAYSIM_BUILD_WEBRTC "Build the WebRTC viewport transport" ON)
    if(VSGRAYSIM_BUILD_WEBRTC)
        find_program(VSGRAYSIM_GO go REQUIRED)
        set(rtc_src "${PROJECT_SOURCE_DIR}/lib/media_runtime/rtc")
        set(rtc_bin "${CMAKE_CURRENT_BINARY_DIR}/vsgraysim_rtc")
        add_custom_command(OUTPUT "${rtc_bin}"
            COMMAND "${VSGRAYSIM_GO}" build -mod=readonly -trimpath -o "${rtc_bin}" .
            WORKING_DIRECTORY "${rtc_src}"
            DEPENDS "${rtc_src}/main.go" "${rtc_src}/go.mod" "${rtc_src}/go.sum"
            VERBATIM)
        add_custom_target(vsgraysim_rtc_worker DEPENDS "${rtc_bin}")
        add_dependencies(vsgraysim_sim_service vsgraysim_rtc_worker)
        target_compile_definitions(vsgraysim_sim_service PRIVATE VSGRAYSIM_RTC=1)
        install(PROGRAMS "${rtc_bin}" DESTINATION bin)
    endif()
endif()
