#ifndef NATIVE_VOXEL_DEFERRED_GLSL
#define NATIVE_VOXEL_DEFERRED_GLSL

// External directional lobes share the screen resolve, independently
// of reflection roughness. Sign identifies broad receivers, +2 wet ground.
const float nativeScreenGlossCutoff=.70;
const float nativeSunResolveTag=4.;
// Only porous receivers need the extra optical fetch in the horizon gather.
const float nativeCanopyResolveTag=8.;
// One integer attachment: incident solar RGB9E5, sqrt(view transmission
// times F0) RGB10 + water film, F90 and pore fraction, diffuse pigment and
// dielectric strength. Preserve the other attachments for reflection and GI.
uint nativeIncidentCode(vec3 value) {
    vec3 flux=clamp(value,vec3(0.),vec3(65408.));
    float peak=max(max(flux.r,flux.g),flux.b);
    int exponent=clamp(int(floatBitsToUint(peak)>>23u)-111,0,31);
    float scale=uintBitsToFloat(uint(151-exponent)<<23u);
    if(peak*scale>=511.5&&exponent<31){++exponent;scale*=.5;}
    uvec3 m=uvec3(flux*scale+.5);
    return m.x|(m.y<<9u)|(m.z<<18u)|(uint(exponent)<<27u);
}

vec3 nativeIncidentValue(uint code) {
    return vec3(uvec3(code,code>>9u,code>>18u)&511u)*uintBitsToFloat(((code>>27u)+103u)<<23u);
}

uvec4 nativeMaterialCode(vec3 incident,vec3 f0,float f90,vec3 pigment,vec3 air,
                         float strength,float film,float pore) {
    uvec3 m=uvec3(sqrt(clamp(f0*air,vec3(0),vec3(1)))*1023.+.5);
    return uvec4(nativeIncidentCode(incident),
        m.x|(m.y<<10u)|(m.z<<20u)|(uint(clamp(film,0.,1.)*3.+.5)<<30u),
        packUnorm4x8(vec4(f90*air,pore)),
        packUnorm4x8(vec4(sqrt(max(vec3(0.),pigment*air)),strength)));
}

float nativeGgxDistributionVisibility(float nh,float nv,float nl,float r4) {
    float a=nh*nh*(r4-1.)+1.;
    float d=r4/max(3.14159265*a*a,1.e-7);
    float v=.5/max(nl*sqrt(nv*nv*(1.-r4)+r4)+nv*sqrt(nl*nl*(1.-r4)+r4),1.e-5);
    return d*v;
}
#endif
