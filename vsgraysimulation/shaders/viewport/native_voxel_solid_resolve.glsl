#include "native_voxel.glsl"
#include "native_voxel_solid_hit.glsl"
#define NATIVE_QUERY_SET 3
#define NATIVE_QUERY_VIEW_BINDING 1
#define NATIVE_QUERY_DIRECTORY_BINDING 2
#define NATIVE_QUERY_CELLS_BINDING 3
#include "native_voxel_query.glsl"

layout(std430,set=3,binding=0) readonly buffer NativeSolidResults {
    NativePackedSolidHit hits[];
} nativeSolid;
layout(location=0) out vec4 linearColor;
#ifdef NATIVE_SOLID_GLASS
layout(set=2,binding=0) uniform sampler2D opaqueColor;
layout(set=2,binding=1) uniform sampler2D opaqueDepth;
#else
layout(location=1) out uint objectId;
layout(location=2) out vec4 motion;
layout(set=1,binding=0) uniform sampler2D solidSurfaceColor;
layout(set=1,binding=3) uniform sampler2D terrainColorPool;
#endif
#ifdef NATIVE_SOLID_HYBRID
layout(location=3) out vec4 lightsNormal;
layout(location=4) out vec4 lightsDiffuseResponse;
layout(location=5) out vec4 lightsIndirectFallback;
layout(location=6) out vec4 lightsSpecularFallback;
#endif

#define NATIVE_SURFACE_SKY
#include "native_voxel_atmosphere.glsl"
#include "native_voxel_cloud_lighting.glsl"
#include "native_voxel_shadow_pages.glsl"
#include "native_voxel_ground_material.glsl"
#include "native_voxel_facade.glsl"
#include "native_voxel_solid_lighting.glsl"
#include "native_voxel_probe_sample.glsl"

#ifndef NATIVE_SOLID_GLASS
float sharedSolarVisibility(ivec2 pixel,NativePackedSolidHit hit,float size) {
    if(view.solarVisibility.w<0.0) {
        uint sampleValue=nativeProbeField.solarVisibility[uint(pixel.y)*view.frame.x+uint(pixel.x)];
        return sampleValue==0u?-1.0:float(sampleValue-1u)*.25;
    }
    if(view.solarVisibility.w==0.0||view.instances[hit.instancePlusOne-1u].flags.z==0u)return -1.0;
    uvec2 lattice=(view.frame.xy+1u)/2u;
    uvec2 base=uvec2(pixel)/2u;
    uint reference=nativeProbeField.solarVisibility[base.y*lattice.x+base.x];
    if(reference==0u)return -1.0;
    if(all(equal(base*2u,uvec2(pixel))))return float(reference-1u)*.25;
    // The native rays remain the authority at penumbras and disjoint or
    // steeply differing receivers. Borrow only unanimous binary visibility.
    if(reference!=1u&&reference!=5u)return -1.0;
    vec3 normal=nativeDecodeSolidNormal(hit.geometricNormal);
    float depthTolerance=max(.16*size,.002*hit.distance);
    const uvec2 corners[4]=uvec2[4](uvec2(0),uvec2(1,0),uvec2(0,1),uvec2(1));
    for(int i=0;i<4;++i) {
        uvec2 at=min(base+corners[i],lattice-1u);
        if(nativeProbeField.solarVisibility[at.y*lattice.x+at.x]!=reference)return -1.0;
        uint pixelIndex=2u*at.y*view.frame.x+2u*at.x;
        NativePackedSolidHit witness=nativeSolid.hits[nativeSolidPrimaryHitIndex(pixelIndex)];
        if(witness.instancePlusOne!=hit.instancePlusOne||abs(witness.distance-hit.distance)>depthTolerance||
           (witness.distance<60.0)!=(hit.distance<60.0)||
           (witness.geometricNormal!=hit.geometricNormal&&
            dot(nativeDecodeSolidNormal(witness.geometricNormal),normal)<.985))return -1.0;
    }
    return float(reference-1u)*.25;
}

vec3 nativeSolidSurfaceColor(uint instance,SolidCell material,vec3 position,float footprint,vec3 base) {
    uint first=view.instances[instance].flags.z;
    if(first==0u||(material.surface&solidColorPatch)==0u)return base;
    SolidInstance shape=view.instances[instance];
    float projectionScale=length(vec3(voxelFrame.cameraClip[0].y,
        voxelFrame.cameraClip[1].y,voxelFrame.cameraClip[2].y));
    float cellFootprint=footprint/(max(.01,projectionScale)*shape.originCell.w);
    float weight=1.0-smoothstep(.25,.80,cellFootprint);
    if(weight<=0.0)return base;
    bool paged=(first&0x80000000u)!=0u;
    ivec2 extent=paged?textureSize(terrainColorPool,0):textureSize(solidSurfaceColor,0);
    uint blockColumns=uint(extent.x)/8u;
    uint tile=paged?material.emission-1u:first+material.emission-2u;
    vec2 pageOrigin=vec2(0);
    if(paged) {
        uint slot=nativeTerrainSlot(first,tile);
        uint columns=uint(extent.x)>>6u;
        pageOrigin=vec2(slot%columns,slot/columns)*64.;
        tile&=255u;
        blockColumns=8u;
    }
    uint chart=material.normal>>24u;
    uint axis=chart&3u;
    bool fine=(chart&4u)!=0u;
    vec3 coordinate=((shape.inversePose*vec4(position,1.0)).xyz-shape.originCell.xyz)/shape.originCell.w;
    vec2 local=fract(vec2(coordinate[(axis+1u)%3u],coordinate[(axis+2u)%3u]));
    uint block=tile/4u,quadrant=tile%4u;
    vec2 firstTexel=vec2(block%blockColumns,block/blockColumns)*8.0;
    if(!fine)firstTexel+=vec2(quadrant%2u,quadrant/2u)*4.0;
    float side=fine?8.0:4.0;
    vec2 address=firstTexel+clamp(local*side,vec2(.5),vec2(side-.5));
    vec3 rgb=paged?textureLod(terrainColorPool,(pageOrigin+address)/vec2(extent),0.0).rgb:
                   textureLod(solidSurfaceColor,address/vec2(extent),0.0).rgb;
    return mix(base,rgb,weight);
}

vec3 nativeTerrainAlbedo(uint instance,vec3 position,vec3 face,vec3 base) {
    SolidInstance shape=view.instances[instance];
    float cellSize=shape.originCell.w;
    vec3 local=(shape.inversePose*vec4(position,1.0)).xyz-shape.originCell.xyz;
    vec3 surfaceNormal=unitOr(mat3(shape.inversePose)*face,vec3(0,1,0));
    if(surfaceNormal.y<.65)return base;
    vec2 centres=local.xz/cellSize-.5;
    vec2 first=floor(centres);
    vec2 blend=smoothstep(vec2(0),vec2(1),fract(centres));
    vec3 result=base;
    for(int z=0;z<=1;++z)for(int x=0;x<=1;++x) {
        ivec2 corner=ivec2(x,z);
        vec2 weight=mix(1.0-blend,blend,notEqual(corner,ivec2(0)));
        if(weight.x*weight.y<.001)continue;
        vec2 point=(first+vec2(corner)+.5)*cellSize;
        float height=local.y-dot(surfaceNormal.xz,point-local.xz)/surfaceNormal.y;
        SolidCell sampleCell;
        uint address;
        if(!nativeVoxelSample(instance,vec3(point.x,height-.08*cellSize,point.y),sampleCell,address))continue;
        if(((sampleCell.surface>>24u)&glassInterface)!=0u)continue;
        vec3 sampleFace=unitOr(unpackSnorm4x8(sampleCell.normal).xyz,surfaceNormal);
        if(dot(surfaceNormal,sampleFace)<.82)continue;
        vec3 delta=unpackUnorm4x8(sampleCell.rgba).rgb-base;
        float contrast=max(max(abs(delta.r),abs(delta.g)),abs(delta.b));
        result+=weight.x*weight.y*(1.0-smoothstep(.065,.17,contrast))*delta;
    }
    return result;
}

vec2 nativeVoxelWeatherBanks(uint instance,vec3 position,vec3 up,float footprint) {
    SolidInstance shape=view.instances[instance];
    float size=shape.originCell.w;
    float contribution=1.0-smoothstep(.32,1.25,footprint);
    if(contribution<=0.0)return vec2(0);
    float radius=clamp(1.05*size,.30,7.0);
    mat3 inversePose=mat3(shape.inversePose);
    vec3 centre=(shape.inversePose*vec4(position,1.0)).xyz-shape.originCell.xyz+
        inversePose*up*clamp(.14*size,.025,.68);
    vec3 dx=inversePose*vec3(radius,0,0),dz=inversePose*vec3(0,0,radius);
    // Opposing occupied neighbors can hold runoff. A single steep
    // side shelters deposition locally but does not seal a basin.
    SolidCell neighbor;
    uint address;
    vec4 banks=vec4(float(nativeVoxelSample(instance,centre-dx,neighbor,address)),
                    float(nativeVoxelSample(instance,centre+dx,neighbor,address)),
                    float(nativeVoxelSample(instance,centre-dz,neighbor,address)),
                    float(nativeVoxelSample(instance,centre+dz,neighbor,address)));
    return contribution*vec2(max(banks.x*banks.y,banks.z*banks.w),dot(banks,vec4(.25)));
}
#endif

NativePackedSolidHit solidHitAt(ivec2 pixel,int pitch) {
    uint index=uint(pixel.y*pitch+pixel.x);
#ifdef NATIVE_SOLID_GLASS
    return nativeSolid.hits[2u*index+1u];
#else
    return nativeSolid.hits[nativeSolidSingleHit()?index:2u*index];
#endif
}

#ifdef NATIVE_SOLID_GLASS
float solidPixelNormalVariance(ivec2 pixel,ivec2 extent,NativePackedSolidHit hit,uint rgba,
                              vec3 geometryNormal,vec3 shadingNormal,float cellSize,float grazing) {
    mat4 clip=voxelFrame.cameraClip;
    float projectionScale=length(vec3(clip[0].y,clip[1].y,clip[2].y));
    float footprint=hit.distance*2.0/(float(extent.y)*max(.01,projectionScale));
    float depthTolerance=max(.75*cellSize,2.0*footprint/max(.15,grazing));
    vec4 material=unpackUnorm4x8(hit.surface);
    vec3 color=unpackUnorm4x8(rgba).rgb;
    float variance=0.0,weight=0.0;
    const ivec2 offsets[4]=ivec2[4](ivec2(-1,0),ivec2(1,0),ivec2(0,-1),ivec2(0,1));
    for(int sampleIndex=0;sampleIndex<4;++sampleIndex) {
        ivec2 tap=pixel+offsets[sampleIndex];
        if(any(lessThan(tap,ivec2(0)))||any(greaterThanEqual(tap,extent)))continue;
        NativePackedSolidHit other=solidHitAt(tap,extent.x);
        if(other.instancePlusOne!=hit.instancePlusOne||abs(other.distance-hit.distance)>depthTolerance)continue;
        vec4 otherMaterial=unpackUnorm4x8(other.surface);
        vec3 delta=abs(unpackUnorm4x8(nativeReadSolidCell(other.cellIndex).rgba).rgb-color);
        if(abs(otherMaterial.g-material.g)>.15||max(max(delta.r,delta.g),delta.b)>.18)continue;
        vec3 face=nativeDecodeSolidNormal(other.geometricNormal);
        if(dot(face,geometryNormal)<.65)continue;
        float alignment=dot(nativeDecodeSolidNormal(other.shadingNormal),shadingNormal);
        if(alignment<.35)continue;
        variance+=clamp(1.0-alignment,0.0,.24);
        weight+=1.0;
    }
    return .32*variance/max(weight,1.0);
}
#else
#include "native_voxel_material_footprint.glsl"
#endif

vec4 solidProjectedNormalFootprint(ivec2 pixel,ivec2 extent,NativePackedSolidHit center,uint rgba,
                                   vec3 ray,vec3 geometry,vec3 shading,vec3 filtered,
                                   float cellSize,float pixelSpan,float paintFilter,inout vec3 base) {
    // At fine voxel sizes a whole pixel can span several contour cells. Use
    // their existing ray hits so the shading footprint follows the viewport.
    // Compare receiver-relative positions, avoiding subtraction of two
    // large world positions high above the terrain.
    const ivec2 offsets[4]=ivec2[4](ivec2(-1,0),ivec2(1,0),ivec2(0,-1),ivec2(0,1));
    vec4 material=unpackUnorm4x8(center.surface);
    vec4 color=unpackUnorm4x8(rgba);
    vec3 anchor=ray*center.distance;
    float tolerance=max(.25*cellSize,.24*pixelSpan);
    uint interfaceKind=(center.surface>>24u)&(contour|glassInterface);
    vec3 sum=filtered;
    float total=1.0;
    vec3 paintSum=vec3(0),paintLow=vec3(1),paintHigh=vec3(0),paintMean=vec3(0);
    int paintTaps=0;
    for(int sampleIndex=0;sampleIndex<4;++sampleIndex) {
        ivec2 pixelAt=pixel+offsets[sampleIndex];
        if(any(lessThan(pixelAt,ivec2(0)))||any(greaterThanEqual(pixelAt,extent)))continue;
        NativePackedSolidHit tap=solidHitAt(pixelAt,extent.x);
        if(tap.instancePlusOne!=center.instancePlusOne||
           ((tap.surface>>24u)&(contour|glassInterface))!=interfaceKind)continue;
        vec3 faceAt=nativeDecodeSolidNormal(tap.geometricNormal);
        float alignment=dot(geometry,faceAt);
        if(alignment<=.92)continue;
        vec2 uv=(vec2(pixelAt)+.5)*voxelFrame.metrics.xy;
        vec3 directionAt=nativeSolidCameraDirection(uv,voxelFrame.inverseClip,voxelFrame.eye.xyz);
        vec3 delta=fma(directionAt,vec3(tap.distance),-anchor);
        float separation=max(abs(dot(delta,geometry)),abs(dot(delta,faceAt)));
        if(separation>=tolerance)continue;
        vec4 materialAt=unpackUnorm4x8(tap.surface);
        float weight=.75*smoothstep(.92,.99,alignment)*(1.0-smoothstep(.4*tolerance,tolerance,separation));
        weight*=1.0-smoothstep(.07,.18,abs(materialAt.g-material.g));
        weight*=1.0-smoothstep(.10,.22,abs(materialAt.r-material.r));
        if(weight<=0.0)continue;
        uint rgbaAt=nativeReadSolidCell(tap.cellIndex).rgba;
        vec4 colorAt=unpackUnorm4x8(rgbaAt),colorDelta=abs(colorAt-color);
        if(paintFilter>0.0&&weight>.34&&colorDelta.a<.025) {
            paintLow=min(paintLow,colorAt.rgb);
            paintHigh=max(paintHigh,colorAt.rgb);
            paintMean+=colorAt.rgb;
            paintSum+=nativeSolidCellAlbedo(rgbaAt);
            ++paintTaps;
        }
        weight*=1.0-smoothstep(.12,.26,max(max(colorDelta.r,colorDelta.g),max(colorDelta.b,colorDelta.a)));
        vec3 normalAt=nativeDecodeSolidNormal(tap.shadingNormal);
        weight*=smoothstep(.50,.88,dot(shading,normalAt));
        sum+=weight*normalAt;
        total+=weight;
    }
    if(paintTaps>=3) {
        // A narrow luminance speck should not dominate a pixel on matte
        // paint. Require neighboring consensus and leave paint boundaries,
        // strong markings and the raw albedo diagnostic intact.
        float count=float(paintTaps);
        vec3 spread=paintHigh-paintLow,delta=abs(paintMean/count-color.rgb);
        float disagreement=max(spread.r,max(spread.g,spread.b));
        float outlier=max(delta.r,max(delta.g,delta.b));
        float support=(1.0-smoothstep(.035,.085,disagreement))*smoothstep(.024,.078,outlier)*
            (1.0-smoothstep(.10,.20,outlier));
        base=mix(base,paintSum/count,.55*paintFilter*support);
    }
    vec3 moment=sum/total;
    return vec4(nativeUnit(moment,filtered),.50*max(0.0,1.0-length(moment)));
}

vec3 solidSkyReflection(vec3 position,vec3 up,vec3 reflection,float roughness,vec3 sky) {
    // At the diffuse limit both sides of the horizon converge to the
    // same irradiance. Share it with the indirect diffuse calculation.
    float filtered=smoothstep(.38,.83,roughness);
    if(filtered>=1.0)return sky;
    float visibility=1.0;
    vec3 ray=reflection;
    if(voxelFrame.options.z!=0u) {
        float elevation=dot(reflection,up);
        float horizon=nativeGeometricHorizon(max(0.0,nativeAltitude(position)));
        float radius=clamp(roughness*roughness*1.20,.008,.25);
        float edge=elevation-horizon;
        if(abs(edge)<radius) {
            visibility=smoothstep(-radius,radius,edge);
            vec3 tangent=nativeUnit(reflection-up*elevation,reflection);
            float mean=clamp(horizon+(radius+max(edge,0.0))*.50,-.99,.99);
            ray=tangent*sqrt(1.0-mean*mean)+up*mean;
        }
    }
    // Only one atmospheric integration site for all horizon cases.
    vec3 glossy=mix(nativeDirectionalSky(position,ray,roughness),sky,filtered);
    return visibility>=1.0?glossy:mix(sky*mix(.085,1.0,filtered),glossy,visibility);
}

vec3 solidVisibleNormal(vec3 normal,vec3 geometryNormal,vec3 viewDirection) {
    if(dot(normal,geometryNormal)<0.0)normal=-normal;
    float facing=dot(normal,viewDirection);
    if(facing>=.001)return normal;
    // Keep the shading normal on the contour's visible side. Rotating it
    // toward the contour avoids a 180-degree normal flip at grazing angles.
    float towardFace=clamp((.001-facing)/max(.001,dot(geometryNormal,viewDirection)-facing),0.0,1.0);
    return nativeUnit(mix(normal,geometryNormal,towardFace),geometryNormal);
}

struct SolidLighting {
    vec3 direct;
    vec3 indirect;
    vec3 specular;
    vec3 diffuseResponse;
    vec3 specularResponse;
};

vec3 solidDirectBrdf(vec3 geometryNormal,vec3 normal,vec3 viewDirection,vec3 lightDirection,vec3 base,vec2 dielectric,
                     float roughness,float metallic,float coverage) {
    float nl=max(0.0,dot(normal,lightDirection));
    float geometricLight=dot(geometryNormal,lightDirection);
    if(nl<=0.0||geometricLight<=0.0)return vec3(0);
    // The sampled shading normal can still face the light where the actual
    // contour turns away. Gradually extinguish that lobe at the geometric
    // terminator so a curved surface does not end in a bright hard band.
    float terminator=clamp(geometricLight/max(1.e-5,nl*dot(geometryNormal,normal)),0.0,1.0);
    terminator*=1.0+terminator*(1.0-terminator);
    // An authored non-metallic matte surface without a dielectric lobe
    // still receives directional diffuse light and the same shadowing.
    if(dielectric.y==0.0&&metallic==0.0)return (coverage*base/nativePi)*(nl*terminator);
    float nv=max(.001,dot(normal,viewDirection));
    vec3 halfVector=nativeUnit(viewDirection+lightDirection,normal);
    float nh=max(0.0,dot(normal,halfVector));
    float lobe=nativeFresnelLobe(dot(viewDirection,halfVector));
    float dielectricFresnel=mix(dielectric.x,dielectric.y,lobe);
    vec3 fresnel=nativeMixedFresnel(base,metallic,dielectricFresnel,lobe);
    float a2=pow(roughness,4.0);
    float denominator=nh*nh*(a2-1.0)+1.0;
    float distribution=a2/max(nativePi*denominator*denominator,1.e-7);
    float geometry=.5/max(nl*sqrt(nv*nv*(1.0-a2)+a2)+nv*sqrt(nl*nl*(1.0-a2)+a2),1.e-5);
    vec3 diffuse=coverage*(1.0-metallic)*(1.0-dielectricFresnel)*base/nativePi;
    return (diffuse+fresnel*distribution*geometry)*(nl*terminator);
}

// The solar compute field, local lights and irradiance probes have distinct
// validity rules. Consume only those needed by the requested output layer.
float solidShadowAt(vec3 position,vec3 geometryNormal,float cellSize,bool terrainSurface,
                    bool sampleDisk,ivec2 pixel,NativePackedSolidHit packedHit) {
    float pageVisibility=nativePagedSunVisibility(position,geometryNormal,
        !terrainSurface);
    float visibility=pageVisibility>0.0?-1.0:0.0;
#ifndef NATIVE_SOLID_GLASS
    if(visibility<0.0)visibility=sharedSolarVisibility(pixel,packedHit,cellSize);
#endif
    if(visibility<0.0)visibility=nativeSolidSunVisibility(position,geometryNormal,cellSize,sampleDisk);
    // Paged shadows include opaque clipped surfaces as well as caster
    // meshes published for solid objects. Take the lower visibility to
    // avoid multiplying the same caster's penumbra into the signal twice.
    visibility=min(visibility,pageVisibility);
    return visibility;
}

vec3 solidDirectLight(vec3 position,vec3 geometryNormal,vec3 normal,vec3 direction,
                      vec3 color,vec2 dielectric,float roughness,float metallic,float solidCoverage,
                      float cellSize,bool terrainSurface,bool sectionCap,ivec2 pixel,NativePackedSolidHit packedHit) {
    vec3 sun=voxelFrame.sunDirection.xyz;
    float nl=max(dot(normal,sun),0.);
    vec3 direct=vec3(0);
    float viewDistance=length(position-voxelFrame.eye.xyz);
    bool sampleDisk=viewDistance<60.0;
    if (!sectionCap&&nl>0.0&&dot(geometryNormal,sun)>0.0&&nativeSunMayContribute()) {
        // A fully blocked page is conclusive. Only launch the voxel shadow
        // rays for a receiver whose page can transmit some direct light.
        float visibility=solidShadowAt(position,geometryNormal,cellSize,terrainSurface,sampleDisk,pixel,packedHit);
        if(visibility>0.0)
            direct=solidDirectBrdf(geometryNormal,normal,direction,sun,color,dielectric,roughness,metallic,solidCoverage)*
                visibility*nativeSunAt(position);
    }
    uint lights=sectionCap?0u:(1u<<view.frame.w)-1u;
#ifndef NATIVE_SOLID_GLASS
    if(lights!=0u) {
        uint base=nativeSolidPrimaryHitIndex(view.frame.x*view.frame.y);
        uint tile=(uint(pixel.y)/8u)*((view.frame.x+7u)/8u)+uint(pixel.x)/8u;
        if(base+tile<uint(nativeSolid.hits.length()))lights&=nativeSolid.hits[base+tile].cellIndex;
    }
#endif
    while(lights!=0u) {
        uint lamp=uint(findLSB(lights));
        lights&=lights-1u;
        vec3 lightDirection;
        vec3 flux=nativeSolidPointAt(view.lights[lamp],position,geometryNormal,cellSize,sampleDisk,lightDirection);
        if(any(greaterThan(flux,vec3(0))))
            direct+=solidDirectBrdf(geometryNormal,normal,direction,lightDirection,color,dielectric,roughness,metallic,solidCoverage)*flux;
    }
    if(!sectionCap&&dot(normal,voxelFrame.moonDirection.xyz)>0.0&&any(greaterThan(voxelFrame.moonRadiance.rgb,vec3(0)))) {
        float visibility=1.0;
        if(voxelFrame.sunDirection.w>0.5) {
            visibility=nativePagedSunVisibility(position,geometryNormal,!terrainSurface);
            if(visibility>0.0)visibility=min(visibility,nativeVoxelSolarVisibility(position,geometryNormal,cellSize,
                voxelFrame.moonDirection.xyz,tan(voxelFrame.atmosphere.w),max(voxelFrame.shadowEnds.w,4096.0),sampleDisk));
        }
        direct+=solidDirectBrdf(geometryNormal,normal,direction,voxelFrame.moonDirection.xyz,color,dielectric,roughness,metallic,solidCoverage)*
            voxelFrame.moonRadiance.rgb*visibility;
    }
    if(!sectionCap)direct+=solidCoverage*(1.0-metallic)*color*nativeLightningDiffuse(position,normal)/nativePi;
    return direct;
}

vec3 solidDiffuseBounce(vec3 position,vec3 geometryNormal,vec3 normal,vec3 up,vec3 receiverSky,
                        vec3 diffuseResponse,bool sectionCap) {
    vec3 diffuseSky=receiverSky*mix(.37,1.0,dot(normal,up)*.5+.5);
    vec3 irradiance=sectionCap?diffuseSky:nativeVoxelProbeIrradiance(position,normal,geometryNormal,diffuseSky);
    return diffuseResponse*irradiance;
}

SolidLighting shadeSolid(vec3 position,vec3 geometryNormal,vec3 normal,vec3 up,vec3 direction,
                         vec3 color,vec3 orm,float solidCoverage,float cellSize,uint receiver,bool terrainSurface,bool sectionCap,
                         float pooling,float specularStrength,ivec2 pixel,NativePackedSolidHit packedHit,uint layer) {
    float roughness=orm.y,metallic=orm.z,ao=orm.x;
    float nv=max(dot(normal,direction),.001);
    vec2 dielectric=nativeDielectricReflectance(specularStrength,pooling);
    bool diffuseOnly=dielectric.y==0.0&&metallic==0.0;
    vec3 f0=mix(vec3(dielectric.x),color,metallic);
    vec3 direct=vec3(0);
    if(layer==0u||layer==1u)
        direct=solidDirectLight(position,geometryNormal,normal,direction,color,dielectric,roughness,metallic,
                                solidCoverage,cellSize,terrainSurface,sectionCap,pixel,packedHit);
    if(layer==1u)return SolidLighting(direct,vec3(0),vec3(0),vec3(0),vec3(0));
    float ambientDielectric=diffuseOnly?0.0:
        dielectric.y*nativeAmbientFresnel(vec3(mix(.04,.0204,pooling)),roughness,nv).x;
    vec3 diffuseResponse=solidCoverage*(1.0-metallic)*(1.0-ambientDielectric)*color*ao;
    vec3 receiverSky=nativeWeatherSky(position,normal);
    vec3 indirect=layer==3u?vec3(0):solidDiffuseBounce(position,geometryNormal,normal,up,receiverSky,
                                                        diffuseResponse,sectionCap);
    float viewDistance=length(position-voxelFrame.eye.xyz);
    if(layer==2u||diffuseOnly)return SolidLighting(direct,indirect,vec3(0),diffuseResponse,vec3(0));
    vec3 ambientFresnel=mix(vec3(ambientDielectric),nativeAmbientFresnel(color,roughness,nv),metallic);
    vec3 reflection=reflect(-direction,normal);
    float specularOcclusion=clamp(pow(nv+ao,exp2(-16.0*roughness-1.0))-1.0+ao,0.0,1.0);
    vec3 specularResponse;
    if(!terrainSurface)
        specularResponse=specularOcclusion*nativeEnvironmentGgx(f0,mix(vec3(dielectric.y),vec3(1),metallic),roughness,nv);
    else
        specularResponse=ambientFresnel*specularOcclusion*(1.0+f0*(roughness*roughness*.45));
    // A zero BRDF response cannot contribute either the environment sample
    // or any of the secondary rays. Preserve all diagnostic channels.
    if(all(equal(specularResponse,vec3(0))))
        return SolidLighting(direct,indirect,vec3(0),diffuseResponse,specularResponse);
    vec3 environment=solidSkyReflection(position,up,reflection,roughness,receiverSky);
    float reflectionExit=dot(reflection,geometryNormal);
    if(!sectionCap&&roughness<.50&&reflectionExit>0.0&&
       (max(max(f0.r,f0.g),f0.b)>.025||pooling>.12)) {
        vec3 tangentOffset=vec3(0);
        float lobeBlend=0.;
#ifndef NATIVE_SOLID_GLASS
        if(!terrainSurface&&viewDistance<32.0&&pooling<.12&&metallic>.28&&roughness>.15) {
            lobeBlend=smoothstep(.15,.21,roughness)*smoothstep(.28,.55,metallic)*
                smoothstep(0.0,max(.015,roughness*roughness),reflectionExit)*
                (1.0-smoothstep(25.0,32.0,viewDistance))*(1.0-smoothstep(.04,.12,pooling));
            // Deterministic quadrature in the plane of incidence. It keeps
            // the lobe centred when a narrow source passes between rays.
            vec3 tangent=nativeUnit(geometryNormal-reflection*dot(geometryNormal,reflection),
                                    nativeSolidUnitTangent(reflection));
            float width=roughness*roughness*mix(1.48,.98,nv);
            tangentOffset=tangent*width;
        }
#endif
        // Dynamic trip count keeps the full secondary voxel traversal out
        // of three separate inlined branches for the common one-ray case.
        vec3 delta=vec3(0),side=vec3(0);
        for(int tap=0;tap<(lobeBlend>0.?3:1);++tap) {
            vec3 ray=tap==0?reflection:nativeUnit(tap==1?reflection-tangentOffset:reflection+tangentOffset,reflection);
            vec3 bounce=nativeSolidReflectionDelta(position,geometryNormal,ray,roughness,cellSize,receiver,environment);
            if(tap==0)delta=bounce;
            else side+=bounce;
        }
        if(lobeBlend>0.)delta=mix(delta,.50*delta+.25*side,lobeBlend);
        environment+=delta*(1.0-smoothstep(.22,.50,roughness));
    }
    return SolidLighting(direct,indirect,specularResponse*environment,diffuseResponse,specularResponse);
}

#ifdef NATIVE_SOLID_GLASS
const uint solidAuthoredTransmission=32u<<24u;

float solidInterfaceTransmission(float cosine,float fromIndex,float toIndex) {
    float eta=fromIndex/toIndex;
    float transmittedSquared=1.0-eta*eta*(1.0-cosine*cosine);
    if(transmittedSquared<=0.0) return 0.0;
    float transmitted=sqrt(transmittedSquared);
    float s=(fromIndex*cosine-toIndex*transmitted)/max(1.e-6,fromIndex*cosine+toIndex*transmitted);
    float p=(toIndex*cosine-fromIndex*transmitted)/max(1.e-6,toIndex*cosine+fromIndex*transmitted);
    return clamp(1.0-.5*(s*s+p*p),0.0,1.0);
}

bool solidTransmissionPixel(vec3 point,float frontDepth,float tolerance,bool matched,out ivec2 pixel) {
    vec4 clip=voxelFrame.cameraClip*vec4(point,1);
    if(clip.w<=0.0||clip.z<=0.0||clip.z>clip.w||any(greaterThanEqual(abs(clip.xy),vec2(clip.w)))) return false;
    ivec2 size=textureSize(opaqueDepth,0);
    pixel=clamp(ivec2((clip.xy/clip.w*.5+.5)*vec2(size)),ivec2(0),size-1);
    float depth=texelFetch(opaqueDepth,pixel,0).r;
    if(depth>frontDepth+1.e-7) return false;
    if(!matched) return true;
    float expected=clip.z/clip.w;
    return abs(expected-depth)<=max(1.e-8,expected*tolerance);
}

vec3 solidGlassTransmission(NativeSolidHit hit,uint instance,vec3 incident,vec3 front,float weight,
                            bool authored,vec3 frontAir) {
    if(weight<=0.0|| (authored&&all(lessThanEqual(hit.base.rgb,vec3(0)))))return vec3(0);
    const float glassIor=1.5;
    float cellSize=view.instances[instance].originCell.w;
    float separation=clamp(cellSize*.008,.00008,.0005);
    vec4 material=view.instances[instance].glassOptics;
    vec4 absorption=view.instances[instance].glassAbsorption;
    float authoredThickness=material.x;
    float cosine=clamp(-dot(front,incident),0.0,1.0);
    if(authored&&authoredThickness<=0.0&&absorption.w<=0.0) {
        // A thin-walled dielectric has parallel interfaces with no spatial
        // separation. Its outgoing ray and opaque background pixel coincide
        // with the camera ray. Keep Fresnel loss at both interfaces.
        float insideCosine=sqrt(max(0.0,1.0-(1.0-cosine*cosine)/(glassIor*glassIor)));
        float thinTransmission=solidInterfaceTransmission(cosine,1.0,glassIor)*
            solidInterfaceTransmission(insideCosine,glassIor,1.0);
        vec3 background=texelFetch(opaqueColor,ivec2(gl_FragCoord.xy),0).rgb;
        return max(vec3(0),background-frontAir)*hit.base.rgb*(thinTransmission*weight);
    }
    vec3 start=hit.worldDepth.xyz;
    vec3 outgoing;
    float transmission;
    float path=0.0;
    if(dot(hit.geometryNormal,incident)<0.0) {
        vec3 inside=refract(incident,front,1.0/glassIor);
        float reach=clamp(max(cellSize*4.0,authoredThickness*6.0),.035,2.0);
        vec3 exitNormal=-front;
        // Trace a genuine back interface where the asset supplies one. Skip
        // other front-facing contours caused by a sloped pane crossing cells.
        float minimum=separation;
        for(int attempt=0;attempt<3;++attempt) {
            NativeVoxelQueryHit back=nativeVoxelTraceInstanceClosest(instance,start,inside,minimum,reach,queryGlass);
            if(back.instance==0xffffffffu) break;
            vec3 candidate=nativeVoxelWorldNormal(back);
            if(dot(candidate,inside)>.035&&dot(candidate,front)<-.30) {
                exitNormal=candidate;
                path=back.distance;
                break;
            }
            minimum=back.distance+separation;
        }
        // A single authored plane still describes a thin pane. Its optical
        // thickness comes from its material, with a thin-glass default.
        if(path<=0.0) path=(authoredThickness>0.0?authoredThickness:.004)/max(.1,-dot(front,inside));
        start=fma(inside,vec3(path),start);
        outgoing=refract(inside,-exitNormal,glassIor);
        transmission=solidInterfaceTransmission(cosine,1.0,glassIor)*
            solidInterfaceTransmission(clamp(dot(exitNormal,inside),0.0,1.0),glassIor,1.0);
    } else {
        outgoing=refract(incident,front,glassIor);
        transmission=solidInterfaceTransmission(cosine,glassIor,1.0);
    }
    if(transmission<=0.0||dot(outgoing,outgoing)<.5) return vec3(0);

    vec3 rayStart=start+outgoing*separation;
    NativeVoxelQueryHit background=nativeVoxelTraceClosest(rayStart,outgoing,0.0,240.0,queryOpaque);
    vec3 radiance;
    ivec2 pixel;
    if(background.instance!=0xffffffffu) {
        vec3 point=fma(outgoing,vec3(background.distance),rayStart);
        float tolerance=clamp(.002+cellSize/max(1.0,distance(point,voxelFrame.eye.xyz)),.002,.03);
        if(solidTransmissionPixel(point,hit.worldDepth.w,tolerance,true,pixel)) {
            radiance=texelFetch(opaqueColor,pixel,0).rgb;
        } else {
            radiance=nativeSolidSecondaryRadiance(background,point,-outgoing);
            if(authored)radiance=nativeAirTransmission(radiance,point);
        }
    } else if(solidTransmissionPixel(rayStart+outgoing*20.0,hit.worldDepth.w,0.0,false,pixel)) {
        radiance=texelFetch(opaqueColor,pixel,0).rgb;
    } else {
        radiance=nativeSkyRadiance(outgoing,false);
    }
    vec3 tint=absorption.w>0.0?absorption.rgb:
        (authored?vec3(1):mix(vec3(1),clamp(hit.base.rgb,vec3(0),vec3(1)),.12));
    float reference=absorption.w>0.0?absorption.w:.004;
    vec3 attenuation=exp(log(clamp(tint,vec3(1.e-6),vec3(1)))*(path/reference));
    // The background comes from camera-space HDR. Remove in-scatter before
    // the pane so the final composition integrates that air only once.
    if(authored)radiance=max(vec3(0),radiance-frontAir)*hit.base.rgb;
    return radiance*attenuation*(transmission*weight);
}
#endif

// Values 1 and 2 are selected only for homogeneous indirect lists. The
// generic pipeline handles mixed lists, partial viewports and glass.
#ifndef NATIVE_SOLID_GLASS
layout(constant_id=1) const uint surfaceClass=0u;
#endif

void main() {
    ivec2 pixel=ivec2(gl_FragCoord.xy);
    // This pass covers exactly the compute target, with the same dimensions
    // and pixel centres. The logical pitch comes from the frame viewport.
    ivec2 extent=ivec2(round(1.0/voxelFrame.metrics.xy));
    NativePackedSolidHit packedHit=solidHitAt(pixel,extent.x);
    if (packedHit.instancePlusOne==0u) discard;
#ifdef NATIVE_SOLID_GLASS
    if(texelFetch(opaqueDepth,pixel,0).r>packedHit.reverseDepth+1.e-7)discard;
#endif
    uint instance = packedHit.instancePlusOne-1u;
    SolidCell material=nativeReadSolidCell(packedHit.cellIndex);
    vec2 uv = (vec2(pixel)+.5)*voxelFrame.metrics.xy;
    vec3 rayDirection = nativeSolidCameraDirection(uv,voxelFrame.inverseClip,voxelFrame.eye.xyz);
    NativeSolidHit hit = nativeUnpackSolidHit(packedHit,voxelFrame.eye.xyz,rayDirection,
        view.instances[instance].flags,view.instances[instance].originCell.w,material.rgba);
#ifdef NATIVE_SOLID_GLASS
    bool terrainSurface=hit.ids.z!=0u;
#else
    bool terrainSurface=surfaceClass==1u||(surfaceClass==0u&&hit.ids.z!=0u);
#endif
    vec3 position=hit.worldDepth.xyz;
    vec3 direction=nativeUnit(voxelFrame.eye.xyz-position,vec3(0,1,0));
    vec3 geometryNormal=dot(hit.geometryNormal,direction)>=0.0?hit.geometryNormal:-hit.geometryNormal;
    vec3 normal=solidVisibleNormal(hit.normalSurface.xyz,geometryNormal,direction);
    uint layer=voxelFrame.options.x;
#ifndef NATIVE_SOLID_GLASS
    if (voxelFrame.options.y!=0u) layer=0u;
#endif
    vec3 up=voxelFrame.options.z!=0u?nativeAirUp(position):vec3(0,1,0);
    vec4 surface=unpackUnorm4x8(hit.ids.y);
    vec3 orm=vec3(surface.b,hit.normalSurface.w,surface.g);
    vec3 base=hit.base.rgb;
    bool sectionCap=(hit.ids.y&(16u<<24u))!=0u;
    float normalLength=1.0;
    vec3 groundFace=nativeUnit(hit.geometryNormal,normal);
    float viewerDistance=length(position-voxelFrame.eye.xyz);
    float grazing=max(.16,abs(dot(groundFace,direction)));
    float groundFootprint=viewerDistance*2.0*max(voxelFrame.metrics.x,voxelFrame.metrics.y)/grazing;
    float exposure=mix(.80,1.0,clamp(orm.x,0.0,1.0));
    float pooling=0.0;
    vec2 storage=vec2(0);
#ifndef NATIVE_SOLID_GLASS
    bool texturedSurface=(material.surface&solidColorPatch)!=0u&&view.instances[instance].flags.z!=0u&&!sectionCap;
    if(texturedSurface)base=nativeSolidSurfaceColor(instance,material,position,groundFootprint,base);
    if(nativeWeatherCoatingActive()&&!sectionCap&&viewerDistance<48.0&&dot(groundFace,up)>.50) {
        float bias=nativeSolidRayBias(uintBitsToFloat(hit.ids.w));
        vec3 exposedOrigin=nativeSolidRayOrigin(position,groundFace,up,bias);
        if(nativeVoxelTraceOccluded(exposedOrigin,up,0.0,18.0))exposure=.08;
        if(terrainSurface&&exposure>.1&&dot(groundFace,up)>.88)
            storage=nativeVoxelWeatherBanks(instance,position,up,groundFootprint);
    }
#endif
    if (terrainSurface) {
#ifndef NATIVE_SOLID_GLASS
        if(!sectionCap && ((material.surface>>24u)&heightPatch)==0u && dot(groundFace,up)>.85 && groundFootprint<1.8*uintBitsToFloat(hit.ids.w)) {
            vec3 filtered=nativeTerrainAlbedo(instance,position,groundFace,base);
            base=mix(base,filtered,1.0-smoothstep(1.05,1.8,groundFootprint/uintBitsToFloat(hit.ids.w)));
        }
#endif
        pooling=nativeGroundMaterial(position,groundFace,up,groundFootprint,sectionCap?0.0:exposure,storage,
            base,orm,normal,normalLength);
    }
    float normalVariance=.5*max(0.0,1.0-normalLength);
    float cellSize=uintBitsToFloat(hit.ids.w);
    float specularStrength=sectionCap?1.0:nativeSolidSpecularStrength(material.shadingNormal);
    if(!sectionCap&&!terrainSurface&&(layer<=3u||layer>=7u)) {
        float pixelSpan=packedHit.distance*2.0/(float(extent.y)*max(.01,
            length(vec3(voxelFrame.cameraClip[0].y,voxelFrame.cameraClip[1].y,voxelFrame.cameraClip[2].y))));
        float projectedWeight=0.0;
        if(((hit.ids.y>>24u)&contour)!=0u)
            projectedWeight=1.0-smoothstep(.50,.85,cellSize*grazing/max(1.e-5,pixelSpan));
#ifdef NATIVE_SOLID_GLASS
        if(orm.y<.54&&projectedWeight<1.0) {
            float footprintWeight=(1.0-smoothstep(.42,.54,orm.y))*(1.0-projectedWeight);
            normalVariance+=footprintWeight*solidPixelNormalVariance(pixel,extent,packedHit,material.rgba,
                hit.geometryNormal,hit.normalSurface.xyz,cellSize,abs(dot(hit.geometryNormal,direction)));
        }
#else
        // As a curved part rolls through grazing view, its projected voxel
        // size can cross the filter width. Fade the shading, not the geometry.
        float resolvedCell=cellSize/max(1.e-5,groundFootprint);
        float footprintWeight=max(1.0-smoothstep(.50,.58,orm.y),smoothstep(.58,.72,resolvedCell));
        // Photo charts use the fitted normal for close matte shading.
        // The screen-footprint filter below still stabilizes small contours.
        bool photoMatte=texturedSurface&&specularStrength==0.0&&orm.z==0.0&&orm.y>=.65;
        if(footprintWeight>0.0&&!photoMatte) {
            uint pixels=view.frame.x*view.frame.y;
            vec4 footprint;
            if(view.solarVisibility.w<0.0&&nativeProbeField.solarVisibility.length()/5u>=pixels) {
                uint address=pixels+4u*(uint(pixel.y)*view.frame.x+uint(pixel.x));
                footprint=uintBitsToFloat(uvec4(nativeProbeField.solarVisibility[address],
                    nativeProbeField.solarVisibility[address+1u],nativeProbeField.solarVisibility[address+2u],
                    nativeProbeField.solarVisibility[address+3u]));
            } else {
                footprint=solidLocalShadingFootprint(material.rgba,packedHit.surface,instance,position,
                    hit.geometryNormal,hit.normalSurface.xyz,orm.y,specularStrength);
            }
            vec3 filteredNormal=nativeUnit(mix(hit.normalSurface.xyz,footprint.xyz,footprintWeight),geometryNormal);
            normal=solidVisibleNormal(filteredNormal,geometryNormal,direction);
            orm.y=sqrt(sqrt(mix(pow(orm.y,4.0),pow(footprint.w,4.0),footprintWeight)));
        }
#endif
        if(projectedWeight>0.0) {
            float paintFilter=0.0;
#ifndef NATIVE_SOLID_GLASS
            if(layer<=3u&&!texturedSurface)
                paintFilter=projectedWeight*smoothstep(.49,.64,orm.y)*(1.0-smoothstep(.12,.32,orm.z));
#endif
            vec4 footprint=solidProjectedNormalFootprint(pixel,extent,packedHit,material.rgba,rayDirection,
                hit.geometryNormal,hit.normalSurface.xyz,normal,cellSize,pixelSpan,paintFilter,base);
            normal=solidVisibleNormal(nativeUnit(mix(normal,footprint.xyz,projectedWeight),geometryNormal),
                geometryNormal,direction);
            normalVariance+=projectedWeight*footprint.w;
        }
    }
#ifndef NATIVE_SOLID_GLASS
    // Work in the same metre chart as the shell fallback. Limit derivatives
    // at cell discontinuities inside nativeFacade. Never shade a cut plane
    // as exterior glazing, even when the underlying voxel is blue.
    vec4 facade=view.instances[instance].glassOptics;
    vec3 paintDx=dFdx(base),paintDy=dFdy(base);
    vec3 positionDx=dFdx(position),positionDy=dFdy(position);
    if(!terrainSurface&&!sectionCap&&facade.w>.5) {
        nativeFacade(position,up,geometryNormal,direction,facade.yz,groundFootprint*.5,
                     paintDx,paintDy,positionDx,positionDy,base,orm,normal,specularStrength);
    }
    if(!terrainSurface&&!sectionCap&&nativeWeatherCoatingActive())
        pooling=nativeWeatherCoating(position,groundFace,up,groundFootprint,0.0,exposure,base,orm,normal);
#endif
    orm.y=clamp(sqrt(sqrt(pow(orm.y,4.0)+(1.0-pooling)*normalVariance)),.04,1.0);

#ifdef NATIVE_SOLID_GLASS

    const bool authoredGlass=(material.surface&solidAuthoredTransmission)!=0u;
    float opticalWeight=authoredGlass?float(material.normal>>24u)/255.0:1.0-hit.base.a;
    float opaqueCoverage=authoredGlass?1.0-opticalWeight:hit.base.a;
    float paneCoverage=authoredGlass?hit.base.a:1.0;
    if(authoredGlass&&paneCoverage<=0.0)discard;
    const float emissionCoverage=authoredGlass?1.0:opaqueCoverage;
#else
    const float opaqueCoverage=1.0;
    const float emissionCoverage=1.0;
    gl_FragDepth=hit.worldDepth.w;
    objectId=hit.ids.x;
    motion=hit.motion;
    if(terrainSurface&&voxelFrame.metrics.z>.002&&orm.y<.62)
        motion.w=(motion.w>.5?1.:-1.)*(6.+orm.y);
#endif
#ifdef NATIVE_SOLID_HYBRID
    lightsNormal=vec4(0);
    lightsDiffuseResponse=vec4(0);
    lightsIndirectFallback=vec4(0);
    lightsSpecularFallback=vec4(0);
#endif
    vec3 emission=sectionCap?vec3(0):emissionCoverage*nativeSolidCellEmission(material);
    if(layer>=5u) {
        vec3 value=vec3(0);
        if(layer==5u)value=emission;
        if(layer==6u)value=base;
        if(layer==7u)value=normal*.5+.5;
        if(layer==8u)value=orm.yzx;
        if(layer==9u)value=vec3(orm.y);
        if(layer==10u)value=vec3(orm.z);
        if(layer==11u)value=vec3(orm.x);
        if(layer==12u)value=nativeCameraNormal(normal);
        if(layer==13u)value=nativeCameraNormal(geometryNormal);
        linearColor=vec4(value,1);
        return;
    }
    vec3 transmission=vec3(0);
#ifdef NATIVE_SOLID_GLASS
    vec3 glassAir=vec3(0),glassAirTransmission=vec3(1);
    if(layer==0u||layer==4u) {
        if(authoredGlass)glassAir=nativeAirTransmission(vec3(0),position,glassAirTransmission);
        float through=opticalWeight*(authoredGlass?1.0-orm.z:1.0);
        transmission=solidGlassTransmission(hit,instance,rayDirection,geometryNormal,through,authoredGlass,glassAir);
    }
#endif
    if(layer==4u) {
#ifdef NATIVE_SOLID_GLASS
        transmission*=paneCoverage;
#endif
        linearColor=vec4(max(transmission,vec3(0)),1);
        return;
    }
    SolidLighting light=shadeSolid(position,geometryNormal,normal,up,direction,base,orm,
        opaqueCoverage,cellSize,instance,terrainSurface,sectionCap,pooling,specularStrength,pixel,packedHit,layer);
    vec3 value=light.direct+light.indirect+light.specular+emission;
    if (layer==0u) {
        vec3 transmittance;
#ifdef NATIVE_SOLID_GLASS
        if(authoredGlass)value=glassAir+value*glassAirTransmission+transmission;
        else
#endif
        value=nativeAirTransmission(value,position,transmittance)+transmission;
#ifdef NATIVE_SOLID_HYBRID
        if (voxelFrame.options.x==0u||voxelFrame.options.x==2u||voxelFrame.options.x==3u) {
            vec3 specularWeight=light.specularResponse*transmittance;
            lightsNormal=vec4(normal,terrainSurface&&voxelFrame.metrics.z>.002?2.+orm.y:orm.y);
            lightsDiffuseResponse=vec4(light.diffuseResponse*transmittance,specularWeight.r);
            lightsIndirectFallback=vec4(light.indirect*transmittance,specularWeight.g);
            lightsSpecularFallback=vec4(light.specular*transmittance,specularWeight.b);
        }
#endif
    }
    switch(layer) {
        case 1u: value=light.direct; break;
        case 2u: value=light.indirect; break;
        case 3u: value=light.specular; break;
    }
#ifdef NATIVE_SOLID_GLASS
    if(authoredGlass) {
        if(layer==0u)value=mix(texelFetch(opaqueColor,pixel,0).rgb,value,paneCoverage);
        else value*=paneCoverage;
    }
#endif
    linearColor=vec4(max(value,vec3(0)),1.0);
}
