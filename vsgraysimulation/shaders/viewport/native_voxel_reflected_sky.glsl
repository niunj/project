#ifndef NATIVE_REFLECTED_SKY_GLSL
#define NATIVE_REFLECTED_SKY_GLSL
#include "native_voxel_ocean_sky_coords.glsl"

// Reproject the extinction-weighted depth from the capture cell. A
// transparent pixel has no reliable optical centre; keep its infinite ray.
vec3 nativeSkyAtlasRay(sampler2D atlas,vec3 origin,vec3 ray) {
    vec4 sample0=textureLod(atlas,nativeOceanSkyUv(ray),0.);
    float depth=1000.*sample0.a;
    vec3 offset=origin-nativeOceanSkyOrigin();
    float distanceM=length(offset);
    float trust=smoothstep(120.,420.,depth)*(1.-smoothstep(.18,.55,distanceM/max(1.,depth)));
    if(trust<.001)return sample0.rgb;
    vec3 adjusted=nativeUnit(ray*depth+offset,ray);
    return mix(sample0.rgb,textureLod(atlas,nativeOceanSkyUv(adjusted),0.).rgb,trust);
}

#ifdef NATIVE_SURFACE_SKY
layout(set=0,binding=8) uniform sampler2D nativeEnvironmentField;
// Filter a cone in direction space. The atlas has a non-linear elevation
// chart and a seam in azimuth, so a constant UV blur is not a roughness lobe.
vec3 nativeDirectionalSky(vec3 position,vec3 ray,float roughness) {
    float altitude=dot(position-voxelFrame.cloudOrigin.xyz,voxelFrame.cloudUp.xyz);
    float span=max(100.,voxelFrame.precipitationWind.z);
    float trust=smoothstep(-.06,.035,ray.y)*(1.-smoothstep(.48*span,.96*span,altitude))*
        (1.-smoothstep(650.,1550.,length(position-nativeOceanSkyOrigin())))*
        (1.-voxelFrame.celestial.y);
    if(voxelFrame.ocean.spectral.z==0u||(voxelFrame.options.w==0u&&isinf(voxelFrame.cloudSun.w)))trust=0.;
    vec3 analytic=vec3(0);
    if(trust<1.)analytic=nativeSkyRadianceAt(position,ray,false);
    if(trust<=0.)return analytic;
    vec3 sky=nativeSkyAtlasRay(nativeEnvironmentField,position,ray);
    vec3 across=nativeUnit(cross(ray,abs(ray.y)<.94?vec3(0,1,0):vec3(1,0,0)),vec3(0,0,1));
    vec3 along=cross(ray,across);
    float cone=roughness*roughness*.81;
    if(cone>.004) {
        vec3 spread=vec3(0);
        for(int j=0;j<4;++j) {
            vec3 offset=(j<2?across:along)*((j%2==0)?cone:-cone);
            vec3 r=normalize(ray+offset);
            spread+=mix(sky,textureLod(nativeEnvironmentField,nativeOceanSkyUv(r),0.).rgb,
                        smoothstep(-.08,.01,r.y));
        }
        sky=mix(sky,spread*.25,.67*smoothstep(.004,.045,cone));
    }
    return mix(analytic,sky,trust);
}
#endif
#endif
