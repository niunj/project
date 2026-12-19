#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_visibility.glsl"
layout(set=0,binding=0) uniform sampler2D opaqueDepth;
layout(set=0,binding=1) uniform sampler2D sceneDepth;
layout(set=0,binding=2) uniform sampler2D opaqueColor;
layout(set=0,binding=3) uniform sampler2D sceneColor;
layout(set=0,binding=4) uniform Frame {
    mat4 currentToPrevious;
    vec4 control;
    vec4 rasterOffset; // UV offset, material diagnostic, motion validity
} frame;
layout(location=0) out vec4 motion;

void main() {
    motion = vec4(0.);
    if (frame.rasterOffset.w < .5) return;

    ivec2 pixel=ivec2(gl_FragCoord.xy);
    float depth=texelFetch(opaqueDepth,pixel,0).r;
    if(depth<=0.||hasTransparentCoverage(pixel,depth,sceneDepth,opaqueColor,sceneColor))return;

    vec2 uv = gl_FragCoord.xy / frame.control.xy;
    vec4 previousClip = frame.currentToPrevious * vec4(uv * 2. - 1., depth, 1.);
    if (previousClip.w <= 0.) return;

    vec3 prior = previousClip.xyz / previousClip.w;
    vec2 priorUV = prior.xy * .5 + .5;
    if (prior.z <= 0. || prior.z > 1. ||
        any(lessThan(priorUV, vec2(0.))) || any(greaterThan(priorUV, vec2(1.)))) return;

    // UV displacement, reprojected reverse-Z depth, and a validity bit.
    motion = vec4(priorUV - uv, prior.z, 1.);
}
