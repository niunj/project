#ifndef VSGRAYSIM_NATIVE_CLOUD_LIGHTING_GLSL
#define VSGRAYSIM_NATIVE_CLOUD_LIGHTING_GLSL

#include "native_voxel_cloud_column.glsl"

// Sky visibility is a broad cone, unlike the narrow solar beam. Shift its
// centre from the sun-projected column back to the local zenith. Four tilted
// samples see the neighbouring gaps even under a dense cloud. The regional
// irradiance already includes mean cloud attenuation; apply only the residual.
vec3 nativeWeatherSky(vec3 p,vec3 n) {
    vec3 sky=nativeDiffuseSkyAt(p,n);
    vec4 chart=voxelFrame.cloudShadowWindow;
    vec3 sun=voxelFrame.sunDirection.xyz;
    if(chart.z<=0.||sun.y<=.04||voxelFrame.celestial.y>=1.||voxelFrame.skyMoment.w<=0.)return sky;
    float altitude=dot(p-voxelFrame.cloudOrigin.xyz,voxelFrame.cloudUp.xyz);
    float clearance=voxelFrame.cloudSun.w-altitude;
    if(clearance<=0.)return sky;
    float distance=min(4400.,clearance+.20*(voxelFrame.precipitationWind.w-voxelFrame.precipitationWind.z));
    vec2 uv=(p.xz-(p.y-chart.w+distance)*sun.xz/sun.y+distance*.38*n.xz-chart.xy)/chart.z;
    float stepUv=.46*distance/chart.z;
    float edge=min(min(uv.x,uv.y),min(1.-uv.x,1.-uv.y))-stepUv;
    if(edge<=0.)return sky;
    vec2 a=stepUv*vec2(.88,.475),b=vec2(-a.y,a.x);
    float open=.36*nativeRegionalShadowTap(uv).r+
        .16*(nativeRegionalShadowTap(uv+a).r+nativeRegionalShadowTap(uv-a).r+
             nativeRegionalShadowTap(uv+b).r+nativeRegionalShadowTap(uv-b).r);
    float weight=smoothstep(0.,.07,edge)*smoothstep(.04,.18,sun.y)*smoothstep(0.,180.,clearance)*
                 (1.-voxelFrame.celestial.y);
    float contrast=weight*clamp(open-voxelFrame.stellarY.w,-1.,1.);
    return sky*(1.+contrast*vec3(.34,.29,.21));
}

bool nativeSunMayContribute() {
    return voxelFrame.celestial.y>0.0||any(greaterThan(voxelFrame.sunRadiance.rgb,vec3(0)));
}

vec3 nativeSunAt(vec3 worldPosition) {
    float blend=voxelFrame.celestial.y;
    vec2 local=nativeRegionalCloudColumn(worldPosition);
    vec3 regional=mix(voxelFrame.sunRadiance.rgb,voxelFrame.cloudSun.rgb*local.x,local.y);
    if(blend<=0.0)return regional;
    vec3 sun=voxelFrame.sunDirection.xyz;
    float mu=dot(nativeAirUp(worldPosition),sun);
    float radius=max(.001,voxelFrame.atmosphere.z);
    vec3 planetary=voxelFrame.celestial.x*1.15*nativeAirBeam(max(0.0,nativeAltitude(worldPosition)),mu,radius);
    float shell=mu>0.0?nativePlanetCloudShadow(worldPosition,sun):1.0;
    // Match the visual shell coverage independently of the planetary sun
    // transition. Apply the local column and shell shadow exactly once.
    // The local extinction has already faded with the regional volumes.
    // Apply that same column to the orbital direct beam inside the atlas.
    return mix(regional,planetary*mix(1.0,local.x,local.y),blend)*
        mix(1.,shell,voxelFrame.planetaryCloud.w);
}

#endif
