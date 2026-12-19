#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_visibility.glsl"
layout(set=0,binding=0) uniform sampler2D opaqueDepth;
layout(set=0,binding=1) uniform sampler2D sceneDepth;
layout(set=0,binding=2) uniform sampler2D opaqueColor;
layout(set=0,binding=3) uniform sampler2D sceneColor;
layout(set=0,binding=4) uniform Object {mat4 previousClip; vec4 flags;} object;
layout(location=0) in vec4 previous;
layout(location=0) out vec4 motion;

void main() {
    ivec2 pixel=ivec2(gl_FragCoord.xy);
    float depth=texelFetch(opaqueDepth,pixel,0).r;
    if(depth<=0.||abs(gl_FragCoord.z-depth)>max(2.e-7,depth*2.e-5))discard;
    motion=vec4(0.);
    if(hasTransparentCoverage(pixel,depth,sceneDepth,opaqueColor,sceneColor))return;
    if(object.flags.x<.5||previous.w<=0.)return;
    vec3 prior=previous.xyz/previous.w;
    vec2 priorUV=prior.xy*.5+.5;
    if(prior.z<=0.||prior.z>1.||any(lessThan(priorUV,vec2(0.)))||any(greaterThanEqual(priorUV,vec2(1.))))return;
    vec2 uv=gl_FragCoord.xy/vec2(textureSize(opaqueDepth,0));
    motion=vec4(priorUV-uv,prior.z,1.);
}
