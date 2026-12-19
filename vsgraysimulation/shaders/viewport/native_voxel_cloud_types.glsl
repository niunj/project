#ifndef VSGRAYSIM_NATIVE_VOXEL_CLOUD_TYPES_GLSL
#define VSGRAYSIM_NATIVE_VOXEL_CLOUD_TYPES_GLSL

#define NATIVE_CLOUD_CAPACITY 64

// Each object occupies 64 bytes in both std140 and std430. XYZ is the
// native, metre-based, Y-up chart. Weather publishes wind-advected centres.
struct NativeCloudObject {
    vec4 centerExtinction; // centre, normalised condensate strength
    vec4 radiiSeed;       // ellipsoid half axes, conservative horizontal reach
    vec4 windTime;        // east wind, stratiform blend, north wind, age in seconds
    vec4 shape;           // cos(yaw), sin(yaw), two stable shape seeds
};

struct NativeCloudVolume {
    vec3 radiance;         // premultiplied, scene-linear in-scattering
    float transmittance;  // multiply the atmosphere or surface behind it
    float weightedDistance; // metre integral weighted by opacity contribution
    uint dominantCloud;   // opacity-weighted majority, 0xffffffffu for no hit
    float dominantConfidence; // 1 for a single object, lower for mixed paths
};

#endif
