#version 450
#extension GL_GOOGLE_include_directive : require
#define NATIVE_QUERY_SET 3
#define NATIVE_QUERY_VIEW_BINDING 1
#define NATIVE_QUERY_DIRECTORY_BINDING 2
#define NATIVE_QUERY_CELLS_BINDING 3
#include "native_voxel_query.glsl"
layout(location=0) noperspective in vec3 nearWorld;
layout(location=1) flat in vec3 raySpan;
layout(location=2) flat in uint caster;
void main() {
    float span=length(raySpan);
    NativeVoxelQueryHit solid=nativeVoxelMiss(span),glass=nativeVoxelMiss(span);
    // Do not stop at the first thin layer. Find the nearest opaque interface
    // and let the hardware depth test merge it with other page contributors.
    nativeVoxelTraceInstance(caster,Ray(nearWorld,raySpan/span),0.0,span,
        queryOpaque,false,false,false,solid,glass);
    if(solid.instance==queryInvalidInstance)discard;
    gl_FragDepth=clamp(1.0-solid.distance/span,0.0,1.0);
}
