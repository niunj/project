#ifndef NATIVE_VOXEL_PROBE_DATA_GLSL
#define NATIVE_VOXEL_PROBE_DATA_GLSL

const ivec3 nativeProbeDimensions=ivec3(8,4,8);
const int nativeProbeLevelSize=8*4*8;
const int nativeProbeCount=2*nativeProbeLevelSize;
const float nativeInteriorSpacing=.5;
const float nativeProbeSpacing=4.0;
const float nativeProbeRange=18.0;
const int nativeProbeRays=16;
const vec3 nativeProbeAxis[6]=vec3[6](vec3(1,0,0),vec3(-1,0,0),vec3(0,1,0),
    vec3(0,-1,0),vec3(0,0,1),vec3(0,0,-1));

struct NativeVoxelProbe {
    ivec4 key; // world lattice coordinates, validity
    vec4 diffuse[6]; // local lamps + emission, open fraction
    vec4 solarTransfer[6]; // three-bounce cosine, BRDF and visibility
    vec4 skyTransfer[6];
    vec2 distanceMoments[6];
};

uint nativeProbeSlot(ivec3 cell) {
    // All dimensions are powers of two, including the vertical window.
    ivec3 address=cell&(nativeProbeDimensions-1);
    return uint((address.z*nativeProbeDimensions.y+address.y)*nativeProbeDimensions.x+address.x);
}

vec3 nativeProbeCentre(ivec3 cell) {return (vec3(cell)+vec3(.5))*nativeProbeSpacing;}

#endif
