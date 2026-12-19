#version 460
#extension GL_GOOGLE_include_directive : require
#include "visible_camera_params.glsl"

layout(set = 0, binding = 1) uniform sampler2D focalIrradiance;
layout(set = 1, binding = 0) uniform SensorView { mat4 vp; vec4 cam; vec4 misc; vec4 eye; } pc;
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outRaw;

uint hash(uint n) {
    n ^= n >> 16;
    n *= 0x7feb352du;
    n ^= n >> 15;
    n *= 0x846ca68bu;
    return n ^ (n >> 16);
}

float uniform01(uint n) { return (float(hash(n) >> 9) + .5) / 8388608.0; }
float normal(uint n) {
    return sqrt(-2.0*log(uniform01(n)))*cos(6.28318530718*uniform01(n ^ 0x9e3779b9u));
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    uint pixel = uint(p.y) * uint(camera.elec.z) + uint(p.x);
    uint fixedPattern = hash(pixel ^ uint(camera.readout.w));
    uint exposure = hash(uint(pc.misc.x));
    float integration=camera.det.y;
#ifdef CAMERA_LONG_EXPOSURE
    integration*=max(1.,camera.qe.w);
    exposure=hash(exposure^0x31ac980bu); // independent temporal shot/read noise
#endif
    vec3 irradiance = max(vec3(0.0), texelFetch(focalIrradiance, p, 0).rgb);
    // Three engineering sub-band centres in R/G/B order. The monochrome
    // detector sums all three sub-bands before conversion and read noise.
    vec3 photonEnergy = 1.98644586e-25 / vec3(.65e-6, .545e-6, .455e-6);
    bool infrared = camera.spectralLens.w > .5;
    if (infrared) photonEnergy = vec3(1.98644586e-25 / (camera.band.z*1e-6));
    float pitchM = camera.det2.y*1e-6;
    vec3 signal = irradiance * (pitchM*pitchM*integration) * camera.qe.xyz / photonEnergy;
    bool mono = camera.focus.w > .5;
    if (mono && !infrared) signal = vec3(dot(signal, vec3(1.0)));
    float netdElectrons = infrared ? camera.spectralLens.z * .78539816339 /
        (camera.optics.x*camera.optics.x) * pitchM*pitchM*integration*camera.qe.x/photonEnergy.x : 0;
    float fullWell = camera.det.w * 1000.0;
    float dark = camera.readout.z * integration;
    float maxDn = exp2(camera.det2.z) - 1.0;
    bool defective = uniform01(fixedPattern ^ 0x23b09aa1u) < camera.nonuniformity.z;
    vec3 dn;
    for (int c = 0; c < (mono ? 1 : 3); ++c) {
        uint seed = hash(fixedPattern ^ (uint(c)+1u)*0xfade9c5bu);
        float response = max(0.0, 1.0 + camera.nonuniformity.x*normal(seed));
        float mean = (defective ? 0.0 : signal[c]*response) + dark;
        float sigma = sqrt(mean + camera.det2.x*camera.det2.x + netdElectrons*netdElectrons);
        float electrons = mean + camera.nonuniformity.y*normal(seed ^ 0x57432569u)
                             + sigma*normal(seed ^ exposure);
        float read = min(electrons, fullWell) * camera.readout.x / fullWell;
        dn[c] = round(clamp(camera.readout.y + read*(maxDn-camera.readout.y), 0.0, maxDn));
    }
    outRaw = vec4(mono ? vec3(dn.r) : dn, 1.0);
}
