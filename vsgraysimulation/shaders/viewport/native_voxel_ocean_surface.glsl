#include "native_voxel_ocean.glsl"

#ifdef NATIVE_OCEAN_SOLID_REFLECTION
#include "native_voxel_solid_hit.glsl"
layout(std430,set=3,binding=0) readonly buffer OceanPrimary {NativePackedSolidHit primary[];};
#endif
bool shadeWater(ivec2 pixel,vec3 direction,float footprint,out vec4 color,out float depthOut) {
#ifdef NATIVE_OCEAN_SOLID_REFLECTION
    uint base=nativeSolidPrimaryHitIndex(view.frame.x*view.frame.y);
    if(uint(primary.length())>base) {
        uint group=(uint(pixel.y)>>3u)*((view.frame.x+7u)/8u)+(uint(pixel.x)>>3u);
        if((primary[base+group].surface&2u)==0u)return false;
    }
#endif
    float surface=texelFetch(sceneDepth,pixel,0).r;
    float sceneDistance=-1.0;
    float bottomDepth=-1.0;
    if(surface>0.0) {
        vec2 ndc=2.0*(vec2(pixel)+.5)*voxelFrame.metrics.xy-1.0;
        vec4 point=voxelFrame.inverseClip*vec4(ndc,surface,1.0);
        if(point.w>1.e-9) {
            vec3 world=point.xyz/point.w;
            sceneDistance=length(world-voxelFrame.eye.xyz);
            float datumDepth=nativeOceanDatum(world.xz).x-world.y;
            if(datumDepth>=-.04)bottomDepth=max(0.0,datumDepth);
        }
    }

    NativeOceanHit water;
    bool hit=nativeOceanIntersect(pixel,direction,footprint,sceneDistance,water);
#ifdef NATIVE_REFLECTION_PASS
    if(!hit||water.distance<24.||water.distance>=2400.||water.depositedFoam>=.01)return false;
#endif
    if(hit && (sceneDistance<0.0||water.distance<sceneDistance)) {
        vec4 clip=voxelFrame.cameraClip*vec4(water.position,1.0);
        float depth=clip.z/max(clip.w,1.e-9);
        if(clip.w>0.0&&depth>=surface&&depth<=1.0) {
            float lengthBehind=sceneDistance<0.0 ? -1.0 : sceneDistance-water.distance;
            // A distant survey can represent the water surface itself. Blend
            // unresolved depth separation before the reverse-Z test changes
            // ownership. Deep water, open background and deck views retain
            // their authored coverage.
            if(lengthBehind>=0.0 && max(NATIVE_OCEAN_FRAME.curvature.x,NATIVE_OCEAN_FRAME.curvature.y)>0.0) {
                float pixelWidth=water.projectedFootprint.z;
                float aerial=smoothstep(100.0,650.0,voxelFrame.eye.y-nativeOceanDatum(voxelFrame.eye.xz).x)
                    *smoothstep(.5,2.5,pixelWidth);
                vec2 gradient=nativeOceanDatum(water.position.xz).yz;
                float separation=lengthBehind*abs(dot(direction,normalize(vec3(-gradient.x,1.0,-gradient.y))));
                float resolved=smoothstep(0.0,clamp(.30*pixelWidth,.35,8.0),separation);
                water.coverage*=mix(1.0,resolved,aerial);
                if(water.coverage<.0001)return false;
            }
            vec3 behind=texelFetch(sceneColor,pixel,0).rgb;
            vec3 radiance=nativeOceanRadiance(pixel,water,direction,behind,lengthBehind,bottomDepth);
            color=vec4(mix(behind,radiance,water.coverage),1.0);
            depthOut=depth;
            return true;
        }
    }
    if(!nativeOceanCameraSubmerged())return false;
    vec3 behind=texelFetch(sceneColor,pixel,0).rgb;
    color=vec4(nativeOceanUnderwaterRadiance(behind,sceneDistance,direction),1.0);
    depthOut=surface;
    return true;
}

#ifdef NATIVE_SEA_COMPUTE
#ifdef NATIVE_REFLECTION_PASS
layout(local_size_x=4,local_size_y=4) in;
#else
layout(local_size_x=8,local_size_y=8) in;
#endif
shared vec3 rays[64];
vec3 waterRay(ivec2 pixel) {
    vec2 ndc=(vec2(pixel)+.5)*voxelFrame.metrics.xy*2.-1.;
    vec4 farPoint=voxelFrame.inverseClip*vec4(ndc,0.,1.);
    return nativeUnit(farPoint.xyz-voxelFrame.eye.xyz*farPoint.w,vec3(0,0,-1));
}
#ifdef NATIVE_OCEAN_SOLID_REFLECTION
layout(constant_id=7) const bool sparseWater=false;
layout(std430,set=2,binding=8) readonly buffer OceanTiles { float words[]; } seaList;
#endif
void main() {
    ivec2 pixel=ivec2(gl_GlobalInvocationID.xy);
#ifdef NATIVE_OCEAN_SOLID_REFLECTION
    if(sparseWater) {
        uint base=history.work.x+3u*gl_WorkGroupID.y;
        ivec2 corner=ivec2(seaList.words[base],seaList.words[base+1u]);
        pixel=corner+ivec2(gl_LocalInvocationID.xy)+8*ivec2(gl_WorkGroupID.x&1u,gl_WorkGroupID.x>>1u);
    }
#endif
#ifdef NATIVE_REFLECTION_PASS
    // One 4x4 group covers the same 8x8 tile as the full-rate pass.
    pixel+=ivec2(gl_LocalInvocationID.xy);
    if(history.work.x==0u)pixel=ivec2(gl_GlobalInvocationID.xy)*2;
    ivec2 representative=pixel;
    pixel=min(pixel+ivec2(1),textureSize(sceneDepth,0)-1);
#else
    oceanPixel=pixel;
#endif
    // Sparse dispatch IDs are queue offsets, not screen positions.
    reflectionBlock=uint(pixel.x^pixel.y)>>3u;
    uint lane=gl_LocalInvocationIndex;
    vec3 direction=waterRay(pixel);
    // Include helper lanes in partial groups before reading the 2x2 quad.
    if(lane==0u)submergedEye=uint(nativeOceanEvaluateEye(nativeOceanWaveExtent()));
    rays[lane]=direction;
    barrier();
#ifdef NATIVE_REFLECTION_PASS
    if(any(greaterThanEqual(representative,textureSize(sceneDepth,0))))return;
    // Match the full-resolution quad exactly, including partial edge tiles.
    float footprint=max(length(direction-waterRay(pixel^ivec2(1,0))),
                        length(direction-waterRay(pixel^ivec2(0,1))));
#else
    if(any(greaterThanEqual(pixel,imageSize(waterResult))))return;
    float footprint=max(length(direction-rays[lane^1u]),length(direction-rays[lane^8u]));
#endif
    vec4 color;
    float depth;
    bool covered=shadeWater(pixel,direction,footprint,color,depth);
#ifdef NATIVE_REFLECTION_PASS
    imageStore(sceneLobe,representative/2,reflectionGuide);
#else
    imageStore(waterResult,pixel,covered?vec4(color.rgb,depth):vec4(0,0,0,-1));
    if((pixel.x&1)==0&&(pixel.y&1)==0)imageStore(nextSpread,pixel/2,freshSpread);
#endif
}
#else
layout(location=0) in vec3 worldRay;
layout(location=0) out vec4 linearColor;
void main() {
    vec3 direction=nativeUnit(worldRay,vec3(0,0,-1));
    float footprint=max(length(dFdx(direction)),length(dFdy(direction)));
    if(!shadeWater(ivec2(gl_FragCoord.xy),direction,footprint,linearColor,gl_FragDepth))discard;
}
#endif
