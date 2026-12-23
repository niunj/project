# Offline compilation keeps runtime acquisition independent of a shader compiler
# or a working-directory search for loose GLSL files.
find_program(native_sensor_glslang glslangValidator HINTS "$ENV{VULKAN_SDK}/bin" REQUIRED)
set(sensor_dir "${CMAKE_CURRENT_BINARY_DIR}/receiver")
file(MAKE_DIRECTORY "${sensor_dir}")
set(sensor_glsl "${PROJECT_SOURCE_DIR}/shaders/env")
file(GLOB sensor_includes CONFIGURE_DEPENDS "${sensor_glsl}/*.glsl" "${PROJECT_SOURCE_DIR}/shaders/viewport/*.glsl")
set(sensor_sources
    gbuffer.rgen gbuffer.rmiss gbuffer.rchit gbuffer_compute.comp
    band_shade.comp sensor_chain.vert sensor_detector.frag sensor_optics.frag
    visible_camera_lens.frag visible_camera_detector.frag visible_camera_isp.frag
    radar_scatter.comp radar_clear.comp radar_zero.comp radar_bin.comp radar_scan.comp
    radar_csr.comp radar_echo.comp radar_echo_reduce.comp radar_fft.comp radar_product.comp
    radar_ground_plot.comp radar_fft_tail.comp radar_transpose.comp)
set(embedded "")
set(lookup "")
macro(receiver_kernel key source)
    string(MAKE_C_IDENTIFIER "${key}" symbol)
    set(header "${sensor_dir}/${symbol}.h")
    add_custom_command(OUTPUT "${header}"
        COMMAND "${native_sensor_glslang}" -V --target-env vulkan1.2 -DRECEIVER_STRIPS=1 "-I${sensor_glsl}"
                ${ARGN} --vn "kernel_${symbol}" "${sensor_glsl}/${source}" -o "${header}"
        DEPENDS "${sensor_glsl}/${source}" ${sensor_includes} VERBATIM)
    list(APPEND receiver_headers "${header}")
    string(APPEND embedded "#include \"${symbol}.h\"\n")
    string(APPEND lookup "    if(name==\"${key}\")return kernel_${symbol};\n")
endmacro()
foreach(shader IN LISTS sensor_sources)
    receiver_kernel("${shader}" "${shader}")
endforeach()
receiver_kernel(cloud_band band_shade.comp -DUSE_VOXEL_CLOUD_FIELD=1)
receiver_kernel(agc sensor_electronics.frag -DSENSOR_AGC_STATS=1)
receiver_kernel(electronics sensor_electronics.frag -DSENSOR_SHARED_AGC=1)
receiver_kernel(long_detector visible_camera_detector.frag -DCAMERA_LONG_EXPOSURE=1)
foreach(pass RANGE 0 2)
    receiver_kernel(histogram${pass} visible_camera_histogram.comp -DHISTOGRAM_PASS=${pass})
endforeach()
file(GENERATE OUTPUT "${sensor_dir}/SensorKernels.cpp" CONTENT
"#include <span>
#include <cstdint>
#include <string_view>
#include <stdexcept>
${embedded}
namespace rockyenv::sensor::native {
std::span<const uint32_t> kernel(std::string_view name) {
${lookup}
    throw std::invalid_argument(\"unknown native sensor kernel\");
}
}
")
add_library(vsgraysim_receiver_kernels STATIC "${sensor_dir}/SensorKernels.cpp" ${receiver_headers})
target_compile_features(vsgraysim_receiver_kernels PRIVATE cxx_std_20)
