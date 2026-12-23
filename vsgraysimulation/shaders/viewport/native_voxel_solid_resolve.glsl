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
#ifdef NATIVE_SOLID_COMPUTE
vec4 linearColor, motion, lightsNormal, lightsDiffuseResponse, lightsIndirectFallback, lightsSpecularFallback;
uint objectId;
#else
layout(location=0) out vec4 linearColor;
#endif
#ifdef NATIVE_SOLID_GLASS
layout(set=2,binding=0) uniform sampler2D opaqueColor;
layout(set=2,binding=1) uniform sampler2D opaqueDepth;
#else
#ifndef NATIVE_SOLID_COMPUTE
layout(input_attachment_index=0,set=0,binding=9) uniform usubpassInput visibleOwner;
layout(location=1) out uint objectId;
layout(location=2) out vec4 motion;
#endif
layout(set=1,binding=0) uniform sampler2D solidSurfaceColor;
layout(set=1,binding=3) uniform sampler2D terrainColorPool;
#endif
#if defined(NATIVE_SOLID_HYBRID) && !defined(NATIVE_SOLID_COMPUTE)
layout(location=3) out vec4 lightsNormal;
layout(location=4) out vec4 lightsDiffuseResponse;
layout(location=5) out vec4 lightsIndirectFallback;
layout(location=6) out vec4 lightsSpecularFallback;
#endif

// The queue proves class 3 has a full compute fit, no coatings, local
// lamps or section cuts. Facade overrides and glossy rays still run.
#ifdef NATIVE_SOLID_GLASS
const bool cachedModel=false;
#else
layout(constant_id=1) const uint surfaceClass=0u;
const bool cachedModel=surfaceClass==3u;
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
        return sampleValue==0u?-1.0:float(sampleValue-1u)/nativeVisibilityScale;
    }
    if(view.solarVisibility.w==0.0||view.instances[hit.instancePlusOne-1u].flags.z==0u)return -1.0;
    uvec2 lattice=(view.frame.xy+1u)/2u;
    uvec2 base=uvec2(pixel)/2u;
    uint reference=nativeProbeField.solarVisibility[base.y*lattice.x+base.x];
    if(reference==0u)return -1.0;
    if(all(equal(base*2u,uvec2(pixel))))return float(reference-1u)/nativeVisibilityScale;
    // The native rays remain the authority at penumbras and disjoint or
    // steeply differing receivers. Borrow only unanimous binary visibility.
    if(reference!=1u&&reference!=1u+uint(nativeVisibilityScale))return -1.0;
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
    return float(reference-1u)/nativeVisibilityScale;
}

vec3 nativeSolidSurfaceColor(uint instance,SolidCell material,vec3 position,float footprint,vec3 base) {
    uint first=view.instances[instance].flags.z;
    if(first==0u||(material.surface&solidColorPatch)==0u)return base;
    SolidInstance shape=view.instances[instance];
    float projectionScale=length(vec3(voxelFrame.cameraClip[0].y,
        voxelFrame.cameraClip[1].y,voxelFrame.cameraClip[2].y));
    float cellFootprint=footprint/(max(.01,projectionScale)*shape.originCell.w);
    if(cellFootprint>=.80)return base;
    float weight=1.0-smoothstep(.25,.80,cellFootprint);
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
    // Quantize the filter coordinate in page space, before the physical
    // atlas offset can round a subtexel across a bilinear weight boundary.
    // 8 fractional bits remain exactly representable in the 4096px pool.
    if(paged)address=roundEven(address*256.)*(1./256.);
    vec3 rgb=paged?textureLod(terrainColorPool,(pageOrigin+address)/vec2(extent),0.0).rgb:
                   textureLod(solidSurfaceColor,address/vec2(extent),0.0).rgb;
    // Constrain every tap to its own chart. A hardware mip chain across
    // this atlas would blend unrelated 4x4 and 8x8 voxel faces.
    // Model decals use the same footprint as paged terrain. Only pay
    // for extra taps when the projected footprint exceeds one texel.
    if((paged?voxelFrame.waterCounts.y>=2u:shape.flags.y==0u)&&cellFootprint*side>1.0){
        vec3 ray=normalize(mat3(shape.inversePose)*(position-voxelFrame.eye.xyz));
        vec2 tangent=vec2(ray[(axis+1u)%3u],ray[(axis+2u)%3u]);
        float ratio=min((!paged||voxelFrame.waterCounts.y==3u)?4.:2.,1./max(.20,abs(ray[axis])));
        // groundFootprint is already stretched by the incidence angle.
        float span=min(side*.82,cellFootprint*side);
        if(span>1.&&ratio>1.15){
            vec2 axisStep=tangent*inversesqrt(max(1.e-6,dot(tangent,tangent)))*span;
            int taps=span>2.5&&ratio>2.?4:2;
            vec3 filtered=vec3(0);
            for(int i=0;i<taps;++i){
                vec2 at=local*side+axisStep*((float(i)+.5)/float(taps)-.5);
                at=firstTexel+clamp(at,vec2(.5),vec2(side-.5));
                filtered+=paged?textureLod(terrainColorPool,(pageOrigin+roundEven(at*256.)/256.)/vec2(extent),0.).rgb:
                                textureLod(solidSurfaceColor,at/vec2(extent),0.).rgb;
            }
            rgb=mix(rgb,filtered/float(taps),smoothstep(1.,1.9,span)*smoothstep(1.15,1.7,ratio));
        }
    }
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
        vec3 delta=nativeSolidCellAlbedo(sampleCell.rgba)-base;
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

#include "native_voxel_projected_material.glsl"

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
    float visibility=-1.;
#ifndef NATIVE_SOLID_GLASS
    visibility=sharedSolarVisibility(pixel,packedHit,cellSize);
#else
    uint pixels=view.frame.x*view.frame.y;
    uint plane=5u+view.frame.w;
    if(view.solarVisibility.w<0.&&uint(nativeProbeField.solarVisibility.length())/pixels>=plane+1u+view.frame.w)
        visibility=uintBitsToFloat(nativeProbeField.solarVisibility[plane*pixels+uint(pixel.y)*view.frame.x+uint(pixel.x)]);
#endif
    if(visibility==0.)return 0.;
    float pageVisibility=nativePagedSunVisibility(position,geometryNormal,!terrainSurface);
    if(pageVisibility==0.)return 0.;
    if(!cachedModel&&visibility<0.0)visibility=nativeSolidSunVisibility(position,geometryNormal,cellSize,sampleDisk);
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
        vec3 flux;
        uint pixels=view.frame.x*view.frame.y;
        uint first=5u;
#ifdef NATIVE_SOLID_GLASS
        first+=1u+view.frame.w;
#endif
        if(cachedModel||(view.solarVisibility.w<0.&&uint(nativeProbeField.solarVisibility.length())/pixels>=first+view.frame.w)) {
            uint packed=nativeProbeField.solarVisibility[(first+lamp)*pixels+uint(pixel.y)*view.frame.x+uint(pixel.x)];
            if(packed==0u)continue;
            flux=nativePointFlux(view.lights[lamp],position,nativeUnpackPointVisibility(packed),lightDirection);
        } else {
            flux=nativeSolidPointAt(view.lights[lamp],position,geometryNormal,cellSize,sampleDisk,lightDirection);
        }
        if(any(greaterThan(flux,vec3(0)))) {
            // Approximate the lamp disk in GGX half-vector space. Flux
            // already contains attenuation. Broaden the normalized lobe
            // instead of clipping bright reflections at a fixed radiance.
            vec3 delta=view.lights[lamp].positionRadius.xyz-position;
            float radius=view.lights[lamp].positionRadius.w;
            float variance=.25*radius*radius/max(1.e-8,dot(delta,delta));
            float lampRoughness=sqrt(sqrt(min(1.,pow(roughness,4.)+variance)));
            direct+=solidDirectBrdf(geometryNormal,normal,direction,lightDirection,color,dielectric,lampRoughness,metallic,solidCoverage)*flux;
        }
    }
    if(!sectionCap&&dot(normal,voxelFrame.moonDirection.xyz)>0.0&&any(greaterThan(voxelFrame.moonRadiance.rgb,vec3(0)))) {
        float visibility=1.0;
        if(!cachedModel&&voxelFrame.sunDirection.w>0.5) {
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
    vec3 indirect=(layer==3u||all(equal(diffuseResponse,vec3(0))))?vec3(0):solidDiffuseBounce(position,geometryNormal,normal,up,receiverSky,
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
    // Broad dry lobes carry very little directional contrast. At distance
    // converge smoothly to the same HDR sky used by the diffuse receiver.
    float skyWidth=roughness;
    if((voxelFrame.waterCounts.w&255u)==1u&&metallic<.02&&pooling<.001)
        skyWidth+=.16*smoothstep(.55,.69,roughness)*smoothstep(18.,66.,viewDistance);
    vec3 environment=solidSkyReflection(position,up,reflection,skyWidth,receiverSky);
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


#ifdef NATIVE_SOLID_COMPUTE
// Recover the facade chart footprint from the same 2x2 pixel quad as the
// fragment path. Reject neighbours on a different wall or behind a silhouette.
void facadeGradient(ivec2 p, ivec2 axis, ivec2 size, NativePackedSolidHit center,
                    vec3 position, vec3 base, float tolerance, out vec3 paint, out vec3 delta) {
    paint=delta=vec3(0);
    int signStep=(dot(vec2(p&ivec2(1)),vec2(axis))>0.)?-1:1;
    ivec2 q=p+axis*signStep;
    if(any(greaterThanEqual(q,size))||texelFetch(resolvedOwner,q,0).x!=
       (0x80000000u|center.instancePlusOne))return;
    NativePackedSolidHit tap=solidHitAt(q,size.x);
    if(abs(tap.distance-center.distance)>tolerance||
       dot(nativeDecodeSolidNormal(tap.geometricNormal),nativeDecodeSolidNormal(center.geometricNormal))<.85)return;
    vec3 ray=nativeSolidCameraDirection((vec2(q)+.5)*voxelFrame.metrics.xy,voxelFrame.inverseClip,voxelFrame.eye.xyz);
    delta=float(signStep)*(voxelFrame.eye.xyz+ray*tap.distance-position);
    paint=float(signStep)*(nativeSolidCellAlbedo(nativeReadSolidCell(tap.cellIndex).rgba)-base);
}
void shadeVisibleVoxel(ivec2 pixel) {
#else
void main() {
    ivec2 pixel=ivec2(gl_FragCoord.xy);
#endif
    // This pass covers exactly the compute target, with the same dimensions
    // and pixel centres. The logical pitch comes from the frame viewport.
    ivec2 extent=ivec2(round(1.0/voxelFrame.metrics.xy));
#if !defined(NATIVE_SOLID_GLASS) && !defined(NATIVE_SOLID_COMPUTE)
    if((subpassLoad(visibleOwner).x&0x80000000u)==0u)discard;
#endif
    NativePackedSolidHit packedHit=solidHitAt(pixel,extent.x);
#ifndef NATIVE_SOLID_COMPUTE
    if (packedHit.instancePlusOne==0u) discard;
#endif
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
    uint layer=cachedModel?0u:voxelFrame.options.x;
#ifndef NATIVE_SOLID_GLASS
    if (voxelFrame.options.y!=0u) layer=0u;
#endif
    vec3 up=voxelFrame.options.z!=0u?nativeAirUp(position):vec3(0,1,0);
    vec4 surface=unpackUnorm4x8(hit.ids.y);
    vec3 orm=vec3(surface.b,hit.normalSurface.w,surface.g);
    vec3 base=hit.base.rgb;
    bool sectionCap=!cachedModel&&(hit.ids.y&(16u<<24u))!=0u;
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
    if(!cachedModel&&nativeWeatherCoatingActive()&&!sectionCap&&viewerDistance<48.0&&dot(groundFace,up)>.50) {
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
        if(projectedWeight>0.0) {
            float paintFilter=0.0;
            vec4 footprint=solidProjectedNormalFootprint(pixel,extent,packedHit,material.rgba,rayDirection,
                hit.geometryNormal,hit.normalSurface.xyz,normal,cellSize,pixelSpan,paintFilter,base);
            normal=solidVisibleNormal(nativeUnit(mix(normal,footprint.xyz,projectedWeight),geometryNormal),
                geometryNormal,direction);
            normalVariance+=projectedWeight*footprint.w;
        }
#else
        uint pixels=view.frame.x*view.frame.y;
        if(cachedModel||(view.solarVisibility.w<0.0&&nativeProbeField.solarVisibility.length()/5u>=pixels)) {
            uint address=pixels+4u*(uint(pixel.y)*view.frame.x+uint(pixel.x));
            normal=nativeDecodeSolidNormal(nativeProbeField.solarVisibility[address]);
            orm.y=uintBitsToFloat(nativeProbeField.solarVisibility[address+1u]);
            normalVariance=uintBitsToFloat(nativeProbeField.solarVisibility[address+2u]);
            uint paint=nativeProbeField.solarVisibility[address+3u];
            if(paint!=0xffffffffu)base=solidUnpackPaint(paint);
        } else {
            solidFilterMaterial(pixel,extent,packedHit,material,instance,hit,rayDirection,geometryNormal,direction,
                groundFootprint,specularStrength,texturedSurface,projectedWeight,pixelSpan,layer,
                base,orm,normal,normalVariance);
        }
#endif
    }
#ifndef NATIVE_SOLID_GLASS
    // Work in the same metre chart as the shell fallback. Limit derivatives
    // at cell discontinuities inside nativeFacade. Never shade a cut plane
    // as exterior glazing, even when the underlying voxel is blue.
    vec4 facade=view.instances[instance].glassOptics;
#ifndef NATIVE_SOLID_COMPUTE
    vec3 paintDx=dFdx(base),paintDy=dFdy(base);
    vec3 positionDx=dFdx(position),positionDy=dFdy(position);
#endif
    if(!terrainSurface&&!sectionCap&&facade.w>.5) {
#ifdef NATIVE_SOLID_COMPUTE
        vec3 paintDx,paintDy,positionDx,positionDy;
        float tolerance=max(cellSize,3.*groundFootprint);
        facadeGradient(pixel,ivec2(1,0),extent,packedHit,position,base,tolerance,paintDx,positionDx);
        facadeGradient(pixel,ivec2(0,1),extent,packedHit,position,base,tolerance,paintDy,positionDy);
#endif
        nativeFacade(position,up,geometryNormal,direction,facade.yz,groundFootprint*.5,
                     paintDx,paintDy,positionDx,positionDy,base,orm,normal,specularStrength);
    }
    if(!cachedModel&&!terrainSurface&&!sectionCap&&nativeWeatherCoatingActive())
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
#ifndef NATIVE_SOLID_GLASS
    if(sectionCap&&nativeSectionOccupancy()&&layer==0u) {
        // A separate inspection palette, never used for beauty shading,
        // picking, the albedo diagnostic, or radiometric measurements.
        // Hatch in local metres so the marks move with the cut object.
        SolidInstance target=view.instances[instance];
        vec3 local=(target.inversePose*vec4(position,1)).xyz-target.originCell.xyz;
        vec3 plane=abs(view.sectionPlane.xyz);
        vec2 st=plane.x>.5?local.yz:plane.y>.5?local.xz:local.xy;
        float period=max(.075,cellSize*2.);
        float weight=1.-smoothstep(.14,.45,groundFootprint/period);
        float hatch=.5+.5*cos((st.x+st.y)*(6.2831853/period));
        bool pane=((material.surface>>24u)&glassInterface)!=0u;
        vec3 pigment=pane?vec3(.055,.58,.72):vec3(.96,.40,.082);
        value=pigment*(.73+.26*weight*(hatch-.5));
        light.diffuseResponse=light.specularResponse=vec3(0);
        light.indirect=light.specular=vec3(0);
    }
#endif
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
