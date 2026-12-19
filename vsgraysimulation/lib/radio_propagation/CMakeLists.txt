cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(VsgraysimRadioPropagation LANGUAGES CXX)
endif()

file(GLOB ntia_p528_sources CONFIGURE_DEPENDS vendor/ntia_p528/src/*/*.cpp)
add_library(vsgraysim_radio_propagation STATIC
    src/Propagation.cpp src/Aeronautical.cpp src/Terrestrial.cpp ${ntia_p528_sources})
add_library(vsgraysim::radio_propagation ALIAS vsgraysim_radio_propagation)
target_compile_features(vsgraysim_radio_propagation PUBLIC cxx_std_17)
target_include_directories(vsgraysim_radio_propagation
    PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
    PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../env_modules/include")

if(TARGET nlohmann_json::nlohmann_json)
    add_library(vsgraysim_radio_products STATIC src/Products.cpp)
    target_link_libraries(vsgraysim_radio_products PUBLIC vsgraysim_radio_propagation nlohmann_json::nlohmann_json)
endif()
