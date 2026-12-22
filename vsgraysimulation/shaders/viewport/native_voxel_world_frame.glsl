struct NativeRadiancePatch {vec4 centreRadius,axis,albedoOpacity;};
layout(std140,set=0,binding=0) uniform NativeScreenFrame {
    mat4 clipFromWorld;
    mat4 worldFromClip;
    vec4 eyeAndGiRange;
    vec4 reflectionRange;
    vec4 sun;
    vec4 incident;
    uvec4 lampInfo;
    vec4 lamps[16];
    vec4 localSky;
    vec4 worldOriginCount;
    NativeRadiancePatch patches[192];
} screenFrame;
const ivec3 lattice=ivec3(32,16,32);
const float probePitch=1.5;

