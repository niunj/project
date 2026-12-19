#version 450
#extension GL_GOOGLE_include_directive : require
#include "native_voxel.glsl"

layout(set=1,binding=0) uniform sampler2D baseColorMap;
layout(location=2) in vec2 texcoord;
layout(location=4) flat in uint drawIndex;

void main() {
    NativeVoxelDraw material=voxelFrame.draws[drawIndex];
    if(nativeCrownDiscard(material,gl_FragCoord.xy))discard;
    if(material.surface.w>0.) {
        float bias=(material.flags.w&4096u)==0u?0.:
            nativeLeafMipBias(material.vegetationUv.x);
        if(texture(baseColorMap,texcoord,bias).a*material.tint.a<material.surface.w)discard;
    }
}
