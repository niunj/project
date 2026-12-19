#include "native_voxel.glsl"
#include "native_voxel_atmosphere.glsl"
#define NATIVE_CLOUD_GLOBAL_BUFFER voxelFrame.clouds
#define NATIVE_CLOUD_GLOBAL_BLOCKERS voxelFrame.cloudLightBlockers
#include "native_voxel_volume_cloud.glsl"

#include "native_voxel_published_cloud.glsl"

#ifdef NATIVE_CLOUD_QUEUE_TRACE
layout(set=0,binding=1) uniform sampler2D opaqueDepth;
#else
layout(set=2,binding=1) uniform sampler2D opaqueDepth;
layout(location=0) in vec3 worldRay;
layout(location=0) out vec4 linearColor;
#endif

#ifdef NATIVE_VOXEL_CLOUD_TRACE
#include "native_voxel_cloud_temporal_depth.glsl"
#ifndef NATIVE_CLOUD_QUEUE_TRACE
layout(location=1) out vec4 cloudMotion;
#endif

vec4 nativeCloudReprojection(NativeCloudVolume volume,vec3 point) {
    vec4 clip=voxelFrame.cameraClip*vec4(point,1.0);
    float depth=nativeCloudHistoryDepth(clip.z/max(1.e-8,clip.w));
    vec4 motion=vec4(0,0,0,depth);
    if(volume.dominantCloud>=uint(NATIVE_CLOUD_CAPACITY)||volume.dominantConfidence<.59)return motion;
    vec4 displacement=voxelFrame.cloudHistoryShift[volume.dominantCloud];
    if(displacement.w<=0.0)return motion;
    NativeCloudObject cloud=voxelFrame.clouds[volume.dominantCloud];
    vec3 cloudOffset=point-voxelFrame.cloudOrigin.xyz;
    float localHeight=dot(cloudOffset,voxelFrame.cloudUp.xyz)-cloud.centerExtinction.y;
    float shear=clamp(localHeight/max(1.0,cloud.radiiSeed.y),-1.0,1.0);
    float opacity=1.0-volume.transmittance;
    // The diffuse edge is carried by the slowly moving billows and faster
    // filaments inside the cloud. Density still uses the exact authored age.
    float tuftFlow=mix(.14,.37,1.0-smoothstep(.10,.58,opacity));
    float shearFlow=mix(.04,.11,1.0-smoothstep(.10,.58,opacity));
    vec3 wind=cloud.windTime.x*voxelFrame.cloudEast.xyz+cloud.windTime.z*voxelFrame.cloudNorth.xyz;
    displacement.xyz-=wind*(tuftFlow+shearFlow*shear)*max(0.0,displacement.w-1.0)*(1.0-cloud.windTime.y);
    vec4 old=voxelFrame.cloudHistoryClip*vec4(point+displacement.xyz,1.0);
    if(old.w>0.0&&old.z>0.0&&old.z<=old.w&&all(lessThan(abs(old.xy),vec2(old.w)))) {
        vec3 ndc=old.xyz/old.w;
        motion.xyz=vec3(ndc.xy,nativeCloudHistoryDepth(ndc.z));
    }
    return motion;
}
#endif

#ifdef NATIVE_CLOUD_GUIDED_TRACE
layout(set=2,binding=2) uniform sampler2D guideRadiance;
layout(set=2,binding=3) uniform sampler2D guideMotion;

#include "native_voxel_cloud_interpolation.glsl"
#endif

vec3 cloudVector(vec3 vector) {
    return vec3(dot(vector,voxelFrame.cloudEast.xyz),dot(vector,voxelFrame.cloudUp.xyz),
        dot(vector,voxelFrame.cloudNorth.xyz));
}

#ifdef NATIVE_CLOUD_BACKDROP
layout(set=2,binding=0) uniform sampler2D regionalSegments;

// Reconstruct only the regional foreground and background. Every display pixel
// still marches the pinned local field and clips to its own opaque endpoint.
bool regionalLayers(ivec2 pixel,float limit,vec2 span,out vec4 front,out vec4 rear,out vec2 moments) {
    ivec2 screen=textureSize(opaqueDepth,0),grid=textureSize(regionalSegments,0);
    grid.y/=3;
    ivec2 node=min(pixel*(grid-1)/(screen-1),grid-2);
    ivec2 lower=(node*(screen-1)+(grid-1)/2)/(grid-1);
    ivec2 upper=((node+1)*(screen-1)+(grid-1)/2)/(grid-1);
    vec2 f=vec2(pixel-lower)/vec2(max(upper-lower,ivec2(1)));
    float chord=span.y>span.x?log2(1.+span.y-span.x):-1.;
    float endpoint=log2(1.+limit);
    front=vec4(0);rear=vec4(0);moments=vec2(0);
    vec4 lo=vec4(65504),hi=vec4(-65504);
    for(int i=0;i<4;++i) {
        ivec2 delta=ivec2(i&1,i>>1),p=node+delta;
        vec4 meta=texelFetch(regionalSegments,p+ivec2(0,2*grid.y),0);
        if(abs(meta.z-endpoint)>.045 || abs(meta.w-chord)>.08)return false;
        vec4 a=texelFetch(regionalSegments,p,0),b=texelFetch(regionalSegments,p+ivec2(0,grid.y),0);
        vec4 signal=vec4(a.a,b.a,dot(a.rgb,vec3(.213,.715,.072)),dot(b.rgb,vec3(.213,.715,.072)));
        lo=min(lo,signal);hi=max(hi,signal);
        vec2 w=mix(1.-f,f,vec2(delta));
        front+=w.x*w.y*a;rear+=w.x*w.y*b;moments+=w.x*w.y*meta.xy;
    }
    moments*=1000.;
    return all(lessThanEqual(hi-lo,vec4(.14,.14,.11+.05*lo.z,.11+.05*lo.w)));
}
#endif

#ifdef NATIVE_CLOUD_QUEUE_TRACE
void integrateCloudPixel(ivec2 pixel,out vec4 linearColor,out vec4 cloudMotion) {
    linearColor=vec4(0);
    cloudMotion=vec4(0);
#else
void main() {
    ivec2 pixel=ivec2(gl_FragCoord.xy);
#ifdef NATIVE_CLOUD_GUIDE_PASS
    // Sample actual display pixels, including the final row and column when
    // the viewport is not a multiple of the lattice spacing.
    pixel=min(pixel*int(voxelFrame.cloudHistorySampling.z),textureSize(opaqueDepth,0)-1);
#elif defined(NATIVE_VOXEL_CLOUD_TRACE)
    if(voxelFrame.cloudHistorySampling.x!=0u) {
        pixel.x=pixel.x*2+int((uint(pixel.y)^voxelFrame.cloudHistorySampling.y)&1u);
        if(pixel.x>=textureSize(opaqueDepth,0).x)discard;
    }
#endif
#ifdef NATIVE_CLOUD_GUIDED_TRACE
    if(nativeCloudGuide(pixel,textureSize(opaqueDepth,0),linearColor,cloudMotion))return;
#endif
#endif
    vec2 ndc=2.0*(vec2(pixel)+.5)*voxelFrame.metrics.xy-1.0;
#ifdef NATIVE_VOXEL_CLOUD_TRACE
    // The full and packed rasters evaluate the same pixel-centred ray
    // and differential. Raster quad derivatives depend on packed parity
    // and the packed viewport is not exactly half width at odd extents.
    vec3 eye=voxelFrame.eye.xyz;
    mat4 inverseClip=voxelFrame.inverseClip;
    vec3 dx=inverseClip[0].xyz-eye*inverseClip[0].w;
    vec3 dy=inverseClip[1].xyz-eye*inverseClip[1].w;
    vec3 rayBase=inverseClip[3].xyz-eye*inverseClip[3].w;
    vec3 unnormalized=rayBase+ndc.x*dx+ndc.y*dy;
    float inverseLength=inversesqrt(max(dot(unnormalized,unnormalized),1.e-16));
    vec3 direction=unnormalized*inverseLength;
    vec2 axial=vec2(dot(direction,dx),dot(direction,dy));
    vec2 pixelSize=2.0*voxelFrame.metrics.xy;
    vec2 tangent2=max(vec2(0),vec2(dot(dx,dx),dot(dy,dy))-axial*axial)*pixelSize*pixelSize;
    float angularFootprint=inverseLength*sqrt(max(tangent2.x,tangent2.y));
#else
    vec3 direction=nativeUnit(worldRay,vec3(0,1,0));
    float angularFootprint=max(length(dFdx(direction)),length(dFdy(direction)));
#endif
    float surface=texelFetch(opaqueDepth,pixel,0).r;
    float limit=160000.0;
    if(surface>0.0) {
        vec4 point=voxelFrame.inverseClip*vec4(ndc,surface,1.0);
        if(point.w>1.e-9)limit=min(limit,length(point.xyz/point.w-voxelFrame.eye.xyz));
    }
    vec3 origin=cloudVector(voxelFrame.eye.xyz-voxelFrame.cloudOrigin.xyz);
    vec3 ray=cloudVector(direction);
    vec3 worldLight,direct;
    nativeCloudIlluminant(worldLight,direct);
    vec3 sun=cloudVector(worldLight);
    vec3 ground=nativeCloudGroundBounce();
    uint count=min(voxelFrame.options.w,uint(NATIVE_CLOUD_CAPACITY));
    // Bin the true display pixel centre (including guide and packed rays).
    // Only primary rays are culled: offscreen upstream shadow casters still
    // participate in the full lighting calculation.
    ivec2 tile=(2*pixel+1)*ivec2(32,18)/(2*textureSize(opaqueDepth,0));
    uvec2 candidates=voxelFrame.cloudScreenColumns[tile.x]&voxelFrame.cloudScreenRows[tile.y];
#ifdef NATIVE_VOXEL_CLOUD_TRACE
    vec2 span=publishedCloud.size.x>0u?publishedCloudSpan(origin,ray,limit):vec2(0);
    bool local=span.y>span.x;
    NativeCloudVolume volume=NativeCloudVolume(vec3(0),1.,0.,0xffffffffu,0.);
    if(!local) {
        volume=nativeMarchClouds(origin,ray,limit,0.0,count,
            sun,direct,voxelFrame.skyRadiance.rgb,ground,angularFootprint,candidates);
    } else {
        // The temporal/guide path uses the same authoritative published field
        // as the direct path.  Generic clouds are marched before and after
        // the local volume so the ordering and optical depth stay identical.
        NativeCloudVolume before=nativeMarchClouds(origin,ray,span.x,0.0,count,
            sun,direct,voxelFrame.skyRadiance.rgb,ground,angularFootprint,candidates);
        volume=before;
        if(volume.transmittance>.002)
            integratePublishedCloud(volume,span,origin,ray,sun,direct,
                nativeSkyIrradianceAt(voxelFrame.eye.xyz+direction*(.5*(span.x+span.y))),angularFootprint);
        if(volume.transmittance>.002&&span.y<limit) {
            NativeCloudVolume after=nativeMarchClouds(origin+span.y*ray,ray,limit-span.y,0.0,count,
                sun,direct,voxelFrame.skyRadiance.rgb,ground,angularFootprint,candidates);
            volume.radiance+=volume.transmittance*after.radiance;
            volume.weightedDistance+=volume.transmittance*(after.weightedDistance+
                span.y*(1.-after.transmittance));
            volume.transmittance*=after.transmittance;
        }
    }
#else
    vec2 span=publishedCloud.size.x>0u?publishedCloudSpan(origin,ray,limit):vec2(0);
    bool local=span.y>span.x;
    NativeCloudVolume volume=NativeCloudVolume(vec3(0),1.,0.,0xffffffffu,0.);
#ifdef NATIVE_CLOUD_BACKDROP
    vec4 front,rear;
    vec2 moments;
    if(regionalLayers(pixel,limit,span,front,rear,moments)) {
        volume.radiance=front.rgb;volume.transmittance=front.a;volume.weightedDistance=moments.x;
        volume.radiance+=volume.transmittance*rear.rgb;
        volume.weightedDistance+=volume.transmittance*moments.y;
        volume.transmittance*=rear.a;
    } else
#endif
    for(int segment=0;segment<(local?2:1);++segment) {
        float start=segment==0?0.:span.y;
        float end=local&&segment==0?span.x:limit;
        NativeCloudVolume regional=nativeMarchClouds(origin+ray*start,ray,end-start,0.,count,
            sun,direct,voxelFrame.skyRadiance.rgb,ground,angularFootprint,candidates);
        volume.radiance+=volume.transmittance*regional.radiance;
        volume.weightedDistance+=volume.transmittance*(regional.weightedDistance+start*(1.-regional.transmittance));
        volume.transmittance*=regional.transmittance;
        if(local&&segment==0)integratePublishedCloud(volume,span,origin,ray,sun,direct,nativeSkyIrradianceAt(voxelFrame.eye.xyz+direction*(.5*(span.x+span.y))),angularFootprint);
        if(volume.transmittance<.002)break;
    }
#endif
    float opacity=1.0-volume.transmittance;
#ifdef NATIVE_CLOUD_QUEUE_TRACE
    if(opacity<1.e-4)return;
#else
    if(opacity<1.e-4)discard;
#endif
    vec3 point=voxelFrame.eye.xyz+direction*(volume.weightedDistance/opacity);
    vec3 radiance=volume.radiance/opacity;
#ifndef NATIVE_VOXEL_CLOUD_TRACE
    radiance+=1.7*nativeLightningGlow(point);
#endif
    vec3 color=nativeAirTransmission(radiance,point);
    linearColor=vec4(color*opacity,opacity);
#ifdef NATIVE_VOXEL_CLOUD_TRACE
    cloudMotion=nativeCloudReprojection(volume,point);
#endif
}
