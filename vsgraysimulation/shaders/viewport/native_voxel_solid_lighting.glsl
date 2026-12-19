#ifndef NATIVE_VOXEL_SOLID_LIGHTING_GLSL
#define NATIVE_VOXEL_SOLID_LIGHTING_GLSL

#include "native_voxel_light_queries.glsl"
#include "native_voxel_reflectance.glsl"

float nativeSolidSunVisibility(vec3 point,vec3 geometryNormal,float cellSize,bool disk) {
    // Only structural occlusion is evaluated here. nativeSunAt applies the
    // cloud transmission to the incident radiance once after this visibility.
    float reach=max(voxelFrame.shadowEnds.w,4096.0);
    float radius=tan(clamp(voxelFrame.atmosphere.z,.0001,.05));
    return nativeVoxelSolarVisibility(point,geometryNormal,cellSize,voxelFrame.sunDirection.xyz,radius,reach,disk);
}

vec3 nativeSolidCellAlbedo(uint rgba) {
    vec3 rgb=unpackUnorm4x8(rgba).rgb;
    return mix(pow((rgb+.055)/1.055,vec3(2.4)),rgb/12.92,lessThanEqual(rgb,vec3(.04045)));
}

vec3 nativeSolidSecondaryRadiance(NativeVoxelQueryHit hit,vec3 position,vec3 outgoing) {
    vec3 face=nativeVoxelWorldNormal(hit);
    if(dot(face,outgoing)<=0.0) return vec3(0);
    vec4 material=unpackUnorm4x8(hit.cell.surface);
    vec3 color=nativeSolidCellAlbedo(hit.cell.rgba);
    vec3 sun=voxelFrame.sunDirection.xyz;
    float cellSize=view.instances[hit.instance].originCell.w;
    float nl=max(0.0,dot(face,sun));
    vec2 dielectric=nativeDielectricReflectance(nativeSolidSpecularStrength(hit.cell.shadingNormal),0.0);
    vec3 diffuse=color*(1.0-material.y)*(1.0-dielectric.x);
    vec3 sunlight=vec3(0);
    if(nl>0.0&&nativeSunMayContribute())
        sunlight=nativeSunAt(position)*(nl/nativePi*nativeSolidSunVisibility(position,face,cellSize,false));
    float lunarCosine=dot(face,voxelFrame.moonDirection.xyz);
    if(lunarCosine>0.0&&any(greaterThan(voxelFrame.moonRadiance.rgb,vec3(0)))) {
        float visibility=nativeVoxelSolarVisibility(position,face,cellSize,voxelFrame.moonDirection.xyz,
            tan(voxelFrame.atmosphere.w),max(voxelFrame.shadowEnds.w,4096.0),false);
        sunlight+=voxelFrame.moonRadiance.rgb*(lunarCosine*visibility/nativePi);
    }
    for(uint index=0u;index<view.frame.w;++index) {
        vec3 direction;
        vec3 flux=nativeSolidPointAt(view.lights[index],position,face,cellSize,false,direction);
        sunlight+=flux*(max(0.0,dot(face,direction))/nativePi);
    }
    vec3 up=voxelFrame.options.z!=0u?nativeAirUp(position):vec3(0,1,0);
    float skyVisibility=mix(.35,1.0,dot(face,up)*.5+.5);
    vec3 ambient=nativeWeatherSky(position,face)*(material.z*skyVisibility);
    vec3 f0=mix(vec3(dielectric.x),color,material.y);
    vec3 specularResponse=view.instances[hit.instance].flags.y!=0u?f0*mix(1.0,.4,material.x):
        nativeEnvironmentGgx(f0,mix(vec3(dielectric.y),vec3(1),material.y),material.x,dot(face,outgoing));
    return diffuse*(sunlight+ambient)+specularResponse*ambient+nativeSolidCellEmission(hit.cell);
}

// Estimate the scene's contribution relative to the prefiltered sky lobe.
// Unoccupied directions therefore retain their share of sky radiance.
vec3 nativeSolidReflectionDelta(vec3 position,vec3 face,vec3 ray,float roughness,
                                float cellSize,uint receiver,vec3 sky) {
    float width=max(.015,roughness*roughness);
    float confidence=smoothstep(0.0,width,dot(ray,face));
    if(confidence<=0.0)return vec3(0);
    float bias=nativeSolidRayBias(cellSize);
    vec3 origin=nativeSolidRayOrigin(position,face,ray,bias);
    NativeVoxelQueryHit hit=nativeVoxelTraceClosest(origin,ray,0.0,mix(220.0,60.0,roughness),queryOpaque);
    if(hit.instance==queryInvalidInstance)return vec3(0);
    confidence*=smoothstep(0.0,width,dot(nativeVoxelWorldNormal(hit),-ray));
    if(hit.instance==receiver)confidence*=smoothstep(.4,2.5,hit.distance/cellSize);
    if(((hit.cell.surface>>24)&thinInterface)!=0u) {
        float hitCell=view.instances[hit.instance].originCell.w;
        float footprint=hit.distance*roughness*roughness/max(hitCell,1.e-5);
        confidence*=1.0-smoothstep(.75,4.0,footprint);
    }
    if(confidence<=0.0)return vec3(0);
    vec3 point=fma(ray,vec3(hit.distance),origin);
    return (nativeSolidSecondaryRadiance(hit,point,-ray)-sky)*confidence;
}

bool nativeSolidRadianceRay(vec3 origin,vec3 direction,float range,out vec3 radiance,out vec3 hitPosition) {
    NativeVoxelQueryHit hit=nativeVoxelTraceClosest(origin,direction,0.0,range,queryOpaque);
    hitPosition=origin;
    radiance=vec3(0);
    if(hit.instance==0xffffffffu) return false;
    hitPosition=fma(direction,vec3(hit.distance),origin);
    radiance=nativeSolidSecondaryRadiance(hit,hitPosition,-direction);
    return true;
}

#endif
