#version 450
#extension GL_GOOGLE_include_directive : require
#include "native_voxel_solid_hit.glsl"
#define NATIVE_QUERY_SET 3
#define NATIVE_QUERY_VIEW_BINDING 1
#define NATIVE_QUERY_DIRECTORY_BINDING 2
#define NATIVE_QUERY_CELLS_BINDING 3
#include "native_voxel_query.glsl"

layout(std430,set=3,binding=0) readonly buffer PrimaryResults {
    NativePackedSolidHit hits[];
} primary;

// Only the opaque interface is an occluder. The visibility pass never
// fetches the cell, surface atlas or radiance and never traces a second ray.
layout(location=0) out uint owner;
void main() {
    uvec2 pixel=uvec2(gl_FragCoord.xy);
    uint index=nativeSolidPrimaryHitIndex(pixel.y*view.frame.x+pixel.x);
    if(primary.hits[index].instancePlusOne==0u)discard;
    owner=0x80000000u|primary.hits[index].instancePlusOne;
    gl_FragDepth=primary.hits[index].reverseDepth;
}
