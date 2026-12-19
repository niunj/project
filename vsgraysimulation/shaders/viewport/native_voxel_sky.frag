#version 450
#extension GL_GOOGLE_include_directive : require
#include "native_voxel.glsl"
#include "native_voxel_atmosphere.glsl"

layout(early_fragment_tests) in;
layout(location=0) in vec3 worldRay;
layout(location=0) out vec4 linearColor;
layout(location=1) out uint objectId;
layout(location=2) out vec4 motion;
#ifdef NATIVE_HYBRID_LIGHTING
layout(location=3) out vec4 normalAndRoughness;
layout(location=4) out vec4 diffuseResponse;
layout(location=5) out vec4 indirectFallback;
layout(location=6) out vec4 specularFallback;
#endif

void main() {
    vec3 ray=nativeUnit(worldRay,vec3(0,1,0));
    // The sky ray's differential measures the real pixel solid angle even
    // at the edge of a wide window. Fullscreen and offscreen use this pass.
    float pixelRadius=.5*sqrt(max(1.e-16,length(cross(dFdx(ray),dFdy(ray)))));
    bool showSky=voxelFrame.options.x==0u||voxelFrame.options.y!=0u;
    linearColor=vec4(showSky?nativeSkyRadianceAt(voxelFrame.eye.xyz,ray,true,pixelRadius,5):vec3(0),1.0);
    objectId=0u;
    motion=vec4(0);
#ifdef NATIVE_HYBRID_LIGHTING
    normalAndRoughness=vec4(0);
    diffuseResponse=vec4(0);
    indirectFallback=vec4(0);
    specularFallback=vec4(0);
#endif
}
