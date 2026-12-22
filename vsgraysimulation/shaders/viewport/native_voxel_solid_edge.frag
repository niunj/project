#version 450
#extension GL_GOOGLE_include_directive : require
#include "native_voxel_solid_hit.glsl"
#define NATIVE_QUERY_SET 3
#define NATIVE_QUERY_VIEW_BINDING 1
#define NATIVE_QUERY_DIRECTORY_BINDING 2
#define NATIVE_QUERY_CELLS_BINDING 3
#include "native_voxel_query.glsl"

layout(set=2,binding=0) uniform sampler2D sceneColor;
layout(set=2,binding=1) uniform sampler2D sceneDepth;
layout(std430,set=3,binding=0) readonly buffer NativeSolidResults {
    NativePackedSolidHit hits[];
} nativeSolid;
layout(location=0) out vec4 linearColor;

#include "native_voxel_solid_edge.glsl"

void main() {
    ivec2 pixel=ivec2(gl_FragCoord.xy),extent=ivec2(view.frame.xy);
    EdgeSurface neighbours[9];
    ivec2 positions[9];
    bool boundary=false,interfaceBoundary=false;
    for(int i=0;i<9;++i) {
        positions[i]=clamp(pixel+edgeTaps[i],ivec2(0),extent-1);
        neighbours[i]=edgeSurface(positions[i],extent);
        if(i>0) {
            boundary=boundary||!sameSurface(neighbours[0],neighbours[i]);
            interfaceBoundary=interfaceBoundary||!sameInterfaces(neighbours[0],neighbours[i]);
        }
    }
    if(!boundary)discard;

    uint instances[edgeInstanceCapacity],count=0u;
    for(int i=0;i<9;++i) {
        for(int kind=0;kind<edgeWitnessKinds;++kind) {
            uint instance=neighbours[i].solid;
#ifndef NATIVE_SOLID_EDGE_OPAQUE
            if(kind==1)instance=neighbours[i].glass;
#endif
            if(instance==0u)continue;
            uint known=0u;
            while(known<count&&instance!=instances[known])++known;
            if(known==count)instances[count++]=instance;
        }
    }
    if(count==0u)discard;

    float blockerDepth=neighbours[0].solid==0u?neighbours[0].depth:0.0;
    vec3 center=texelFetch(sceneColor,pixel,0).rgb;
    vec3 color=vec3(0);
    bool changed=false;
    // Distinct projected sample positions keep horizontal, vertical and
    // diagonal edges from switching two rays at once as an object moves.
    int samples=4;
    for(int i=0;i<samples;++i) {
        vec2 offset=edgeOffsets[i];
        EdgeSurface sampleSurface=edgeRay((vec2(pixel)+.5+offset)/vec2(extent),instances,count,blockerDepth);
        if(sameSurface(neighbours[0],sampleSurface)) {
            color+=center;
            continue;
        }
        vec3 radiance=vec3(0);
        float support=0.0;
        for(int j=1;j<9;++j) {
            if(!sameSurface(sampleSurface,neighbours[j]))continue;
            if(neighbours[j].depth+depthTolerance(blockerDepth)<blockerDepth)continue;
            vec2 span=vec2(positions[j]-pixel)-offset;
            float weight=edgeWitnessWeight(span,sampleSurface.solidDistance-neighbours[j].solidDistance,
                sampleSurface.solid==0u?1.:max(.015*sampleSurface.solidDistance,1.35*view.instances[sampleSurface.solid-1u].originCell.w));
            radiance+=texelFetch(sceneColor,positions[j],0).rgb*weight;
            support+=weight;
        }
        // A subpixel ray decides coverage. Read radiance only from matching
        // visible witnesses; leave unresolved materials with the centre color.
        changed=changed||support>0.0;
        color+=support>0.0?radiance/support:center;
        // Refine genuine fractional silhouette or glass coverage. Broad
        // surfaces and internal depth transitions keep the original cost.
        if(interfaceBoundary&&changed) samples=8;
    }
    if(!changed)discard;
    linearColor=vec4(color/float(samples),1);
}
