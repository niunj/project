#ifndef NATIVE_VOXEL_SHADOW_PAGES_GLSL
#define NATIVE_VOXEL_SHADOW_PAGES_GLSL

#ifndef NATIVE_SHADOW_BINDING
#define NATIVE_SHADOW_BINDING 1
#endif
layout(set=0,binding=NATIVE_SHADOW_BINDING) uniform sampler2DShadow nativeShadowMap;

// Matches NativeShadowPages. Every physical tile includes two texels of
// actual neighboring light-space coverage for the 3x3 receiver filter.
const uint nativeShadowGrid=12u;
const uint nativeShadowPagePixels=128u;
const uint nativeShadowGutter=2u;
const uint nativeShadowAtlasAxis=20u;
const uint nativeShadowStride=nativeShadowPagePixels+2u*nativeShadowGutter;
const float nativeShadowAtlasExtent=float(nativeShadowStride*nativeShadowAtlasAxis);

float nativeTerrainShadowTap(vec2 tap,vec2 centre,vec2 gradient,float reference) {
    return texture(nativeShadowMap,vec3(tap/nativeShadowAtlasExtent,reference+dot(gradient,tap-centre)));
}

float nativeVirtualSunSample(uint level,vec3 position,vec3 normal,bool followReceiverPlane,
                             float terrainFilterBlend,out bool covered) {
    covered=false;
    mat4 shadowClip=voxelFrame.lightClip[level];
    vec3 rowX=vec3(shadowClip[0][0],shadowClip[1][0],shadowClip[2][0]);
    vec3 rowZ=vec3(shadowClip[0][2],shadowClip[1][2],shadowClip[2][2]);
    float texelClipSpan=2.0/float(nativeShadowPagePixels*nativeShadowGrid);
    float metresPerTexel=texelClipSpan/max(length(rowX),1.e-9);
    // Normal-offset receiver: lifting the sample point along the receiver
    // normal by a fraction of a light texel suppresses grazing-slope acne
    // without the contact-shadow detachment a larger constant depth bias
    // causes when the sun sits low.
    vec4 projected=shadowClip*vec4(position+normal*(.55*metresPerTexel),1.0);
    vec3 uvDepth=vec3(projected.xy*.5+.5,projected.z);
    if(any(lessThan(uvDepth,vec3(0)))||any(greaterThan(uvDepth,vec3(1))))return 1.0;

    vec2 logical=clamp(uvDepth.xy*float(nativeShadowGrid),vec2(0),vec2(float(nativeShadowGrid)-.00001));
    uvec2 cell=uvec2(logical);
    uint index=(level*nativeShadowGrid+cell.y)*nativeShadowGrid+cell.x;
    uint slot=voxelFrame.shadowPageTable[index];
    if(slot==0u)return 1.0;
    covered=true;
    if(slot==0xffffffffu)return 1.0;

    slot-=1u;
    vec2 physical=vec2(slot%nativeShadowAtlasAxis,slot/nativeShadowAtlasAxis)*float(nativeShadowStride);
    vec2 centre=physical+float(nativeShadowGutter)+(logical-vec2(cell))*float(nativeShadowPagePixels);
    vec2 first=physical+.5,last=physical+float(nativeShadowStride)-.5;
    vec3 light=voxelFrame.sunDirection.w>0.5?voxelFrame.moonDirection.xyz:voxelFrame.sunDirection.xyz;
    float slope=1.0-clamp(dot(normal,light),0.0,1.0);
    float depthPerMetre=length(rowZ);
    float reference=uvDepth.z+(.28+1.45*slope*slope)*metresPerTexel*depthPerMetre;
    float visible=0.0;
    if(followReceiverPlane) {
        // Evaluate comparison depths on the receiving face. The light
        // matrices are orthographic and their Z rows point toward the sun.
        // A shared depth for the kernel makes a sloping skin occlude itself.
        vec3 rowY=vec3(shadowClip[0][1],shadowClip[1][1],shadowClip[2][1]);
        float incidence=dot(normal,rowZ)/max(depthPerMetre,1.e-9);
        if(incidence>=.12) {
            vec2 across=vec2(dot(normal,rowX)/max(dot(rowX,rowX),1.e-16),
                             dot(normal,rowY)/max(dot(rowY,rowY),1.e-16));
            vec2 depthGradient=-across*(texelClipSpan*depthPerMetre/incidence);
            if(terrainFilterBlend>=1.0) {
                // Bilinear coverage from four comparisons on the same plane.
                // Far ground retains slope correction at every depth tap.
                vec2 a=floor(centre-.5)+.5;
                vec2 f=centre-a;
                float upper=mix(
                    nativeTerrainShadowTap(clamp(a,first,last),centre,depthGradient,reference),
                    nativeTerrainShadowTap(clamp(a+vec2(1,0),first,last),centre,depthGradient,reference),f.x);
                float lower=mix(
                    nativeTerrainShadowTap(clamp(a+vec2(0,1),first,last),centre,depthGradient,reference),
                    nativeTerrainShadowTap(clamp(a+vec2(1,1),first,last),centre,depthGradient,reference),f.x);
                return mix(upper,lower,f.y);
            }
            vec2 texelCentre=floor(centre)+.5;
            float totalWeight=0.0;
            for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x) {
                // Snap the comparison to one texel. Filter the comparisons
                // ourselves so neighboring depths each use their own plane Z.
                vec2 tap=clamp(texelCentre+vec2(x,y),first,last);
                vec2 offset=tap-centre;
                vec2 support=max(vec2(0),1.0-abs(offset)*mix(2.0/3.0,1.0,terrainFilterBlend));
                float weight=support.x*support.y;
                visible+=weight*nativeTerrainShadowTap(tap,centre,depthGradient,reference);
                totalWeight+=weight;
            }
            return visible/max(totalWeight,1.e-6);
        }
    }
    if(voxelFrame.waterCounts.y==1u&&level>=1u){
        vec2 a=floor(centre-.5)+.5;
        vec2 f=centre-a;
        for(int y=0;y<=1;++y)for(int x=0;x<=1;++x){
            vec2 offset=vec2(x,y);
            vec2 w=mix(1.-f,f,offset);
            vec2 tap=clamp(a+offset,first,last)/nativeShadowAtlasExtent;
            visible+=w.x*w.y*texture(nativeShadowMap,vec3(tap,reference));
        }
        return visible;
    }
    for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x) {
        vec2 tap=clamp(centre+vec2(x,y),first,last)/nativeShadowAtlasExtent;
        visible+=texture(nativeShadowMap,vec3(tap,reference));
    }
    return visible/9.0;
}

float nativeVirtualSunSample(uint level,vec3 position,vec3 normal,out bool covered) {
    return nativeVirtualSunSample(level,position,normal,false,0.0,covered);
}

float nativePagedSunVisibility(vec3 position,vec3 normal,bool followReceiverPlane) {
    float distance=(voxelFrame.cameraClip*vec4(position,1)).w;
    vec4 ends=voxelFrame.shadowEnds;
    if(distance>=ends.w)return 1.0;
    uint level=distance<ends.x?0u:distance<ends.y?1u:distance<ends.z?2u:3u;
    bool fast=voxelFrame.waterCounts.y==1u;
    float terrainFilterBlend=followReceiverPlane?(fast?smoothstep(58.,115.,distance):smoothstep(140.,220.,distance)):0.;
    bool covered;
    float primary=nativeVirtualSunSample(level,position,normal,followReceiverPlane,terrainFilterBlend,covered);
    while(!covered&&level<3u)
        primary=nativeVirtualSunSample(++level,position,normal,followReceiverPlane,terrainFilterBlend,covered);
    float blend=smoothstep(ends[level]*.83,ends[level],distance);
    if(blend<=0.0)return primary;
    if(level==3u)return mix(primary,1.0,blend);
    bool adjacentCovered;
    float adjacent=nativeVirtualSunSample(level+1u,position,normal,followReceiverPlane,terrainFilterBlend,adjacentCovered);
    return adjacentCovered?mix(primary,adjacent,blend):primary;
}

float nativePagedSunVisibility(vec3 position,vec3 normal) {
    return nativePagedSunVisibility(position,normal,false);
}

#endif
