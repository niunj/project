#version 450
#extension GL_GOOGLE_include_directive : require
#include "native_voxel.glsl"
#define DISPLAY_ADVECTED_WISPS
#include "native_voxel_exhaust.glsl"
layout(set=2,binding=1) uniform sampler2D opaqueDepth;
layout(location=0) in vec3 worldRay;
layout(location=0) out vec4 linearColor;
void main() {
    vec3 ray=normalize(worldRay);vec3 eye=voxelFrame.eye.xyz;
    ivec2 pixel=ivec2(gl_FragCoord.xy);ivec2 size=textureSize(opaqueDepth,0);
    float depth=texelFetch(opaqueDepth,pixel,0).r,rangeM=1.e8;
    if(depth>0.0) {
        vec4 point=voxelFrame.inverseClip*vec4((vec2(pixel)+.5)/vec2(size)*2.0-1.0,depth,1.0);
        if(point.w>0.0)rangeM=length(point.xyz/point.w-eye);
    }
    vec4 result=vec4(0);
    [[dont_unroll]] for(uint i=0u;i<uint(voxelFrame.exhaustInfo.x);++i) {
        OpticalExhaust jet=OpticalExhaust(voxelFrame.exhaustMedia[i*4u],voxelFrame.exhaustMedia[i*4u+1u],
            voxelFrame.exhaustMedia[i*4u+2u],voxelFrame.exhaustMedia[i*4u+3u]);
        vec3 scatter=250.0*.08*(voxelFrame.skyRadiance.rgb+voxelFrame.sunRadiance.rgb*.25+voxelFrame.moonRadiance.rgb*.25);
        vec4 value=integrateOpticalMedium(jet,eye,ray,rangeM,vec3(.59,.50,.38),vec3(.78,.59,.50),jet.extinction.x,scatter);
        // Convert physical visible band radiance to this renderer's daylight scene units.
        result.rgb=result.rgb*(1.0-value.a)+value.rgb/250.0;
        result.a=1.0-(1.0-result.a)*(1.0-value.a);
    }
    linearColor=result;
}
