#ifndef NATIVE_VOXEL_OCEAN_TYPES_GLSL
#define NATIVE_VOXEL_OCEAN_TYPES_GLSL

const int nativeOceanWaveCount=16;
const int nativeOceanWakeCount=24,nativeOceanFoamCount=192;

// Fixed-layout authored water payload. Phase is wrapped in double on the
// host at the scene snapshot time, as in the existing ocean wave field.
struct NativeOceanParameters {
    vec4 region;       // mean chart y at x/z=0, square half-extent, bottom y, edge feather (m)
    vec4 curvature;    // inverse east/north radii, sin/cos chart heading
    vec4 wind;         // local wind direction x/z, speed (m/s), base perceptual roughness
    vec4 absorption;   // RGB absorption in inverse metres, water index of refraction
    vec4 scattering;   // RGB scattering in inverse metres, authored whitecap factor
    uvec4 spectral;    // active harmonics, water enabled, HDR sky cache, opaque geometry available
    vec4 spectrum[nativeOceanWaveCount]; // amplitude (m), wave number, direction x/z
    vec4 phases[nativeOceanWaveCount];   // x=gravity phase, y=short-wave phase, [2].w=wave envelope, [3..6].w=suffix minimum wave numbers, [7].w=unresolved slope variance, [8..11].w=remaining amplitude incl. wake
                                        // [0].zw=mean chart gradient, [1..4].z=packet drift (m), [1].w=resolved local water coverage, [12..15].zw=short-wave packet phase offset
    vec4 wakeNear;                      // minimum x/z, inverse span, height envelope
    vec4 wakeFar;
    vec4 foamPattern;                   // xy: foam advection; z: estimated floor cutoff; w: minimum drawn sea half extent
    vec4 foamPhaseRotation[nativeOceanWaveCount]; // cos/sin pairs at two foam lifetimes
};

struct NativeOceanDisturbance {
    uvec4 counts; // wake packets, foam deposits, enabled, reserved
    vec4 packets[nativeOceanWakeCount]; // advected position, expanding radius, amplitude
    vec4 waveShape[nativeOceanWakeCount]; // packet width, wave number
    vec4 foam[nativeOceanFoamCount]; // advected position, along/across extent
    vec4 foamShape[nativeOceanFoamCount]; // normalized heading, weight, pattern seed
    vec4 foamContour[nativeOceanFoamCount]; // signed half-beam, forward sign, age or stern core, profile type
};

#endif
