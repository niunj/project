#ifndef NATIVE_LIGHTING_TABLES_GLSL
#define NATIVE_LIGHTING_TABLES_GLSL
// Each block fits the Vulkan minimum 16 KiB uniform-buffer range. Packed
// DFG coefficients keep their original UNORM16 precision and interpolation.
layout(std140,set=0,binding=13) uniform NativeAirColumns {
    vec4 airColumns[768];
} opticalDepth;
layout(std140,set=0,binding=14) uniform NativeScattering {
    vec4 airDiffuse[384];
    uvec4 environmentGgxDfg[64];
} opticalResponse;
#endif
