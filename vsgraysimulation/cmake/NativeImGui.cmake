# A single Dear ImGui implementation for all application windows. The compatibility
# renderer consumes the same library while it remains in the product.
set(_dear_imgui "${PROJECT_SOURCE_DIR}/third_party/support/imgui")
set(_implot "${PROJECT_SOURCE_DIR}/third_party/support/implot")
add_library(vsgraysim_imgui STATIC
    "${PROJECT_SOURCE_DIR}/lib/voxel_ui/VulkanUiPass.cpp"
    "${_implot}/implot.cpp" "${_implot}/implot_items.cpp"
    "${_dear_imgui}/imgui.cpp"
    "${_dear_imgui}/imgui_draw.cpp"
    "${_dear_imgui}/imgui_tables.cpp"
    "${_dear_imgui}/imgui_widgets.cpp"
    "${_dear_imgui}/backends/imgui_impl_vulkan.cpp"
    "${_dear_imgui}/misc/cpp/imgui_stdlib.cpp")
target_include_directories(vsgraysim_imgui PUBLIC "${_dear_imgui}" "${_implot}" "${PROJECT_SOURCE_DIR}/lib/voxel_ui")
target_compile_definitions(vsgraysim_imgui PUBLIC "IMGUI_USER_CONFIG=<VoxelImGuiConfig.h>")
target_link_libraries(vsgraysim_imgui PUBLIC Vulkan::Vulkan)
set_target_properties(vsgraysim_imgui PROPERTIES POSITION_INDEPENDENT_CODE ON)
