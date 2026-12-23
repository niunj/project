#ifndef NATIVE_VOXEL_SHORE_GLSL
#define NATIVE_VOXEL_SHORE_GLSL
#include "native_voxel_ocean_sky_coords.glsl"

// Wetting is a BRDF change on existing land. Do not create water or alter
// the surveyed elevation. Bound the margin to the authored water domain.
float nativeWashMargin(vec3 p,float footprint,float vegetation,float exposure) {
    float margin=voxelFrame.groundResponse.z;
    if(voxelFrame.ocean.spectral.y==0u||margin<=0.0||exposure<=.0)return 0.;
    float edge=voxelFrame.ocean.region.y-max(abs(p.x),abs(p.z));
    if(edge<=0.)return 0.;
    float h=p.y-nativeOceanDatum(p.xz).x;
    if(abs(h)>margin+1.25)return 0.;
    vec3 noise=nativeGroundDetail(p.xz,1.6,footprint);
    float swell=min(.48,voxelFrame.ocean.phases[2].w*.32);
    // Same low-frequency swell and simulation phase as the water pass.
    // Keep the high-water damp band while only the fresh wash advances.
    float tide=0.;
    for(uint i=0u;i<min(voxelFrame.ocean.spectral.x,6u);++i) {
        vec4 wave=voxelFrame.ocean.spectrum[i];
        float resolved=1.-smoothstep(.55,2.6,wave.y*footprint);
        tide+=wave.x*resolved*cos(wave.y*dot(wave.zw,p.xz)+voxelFrame.ocean.phases[i].x);
    }
    float reach=margin*(1.+noise.x*.55)+swell;
    float fade=smoothstep(0.,max(.5,voxelFrame.ocean.region.w),edge);
    float band=max(.035,footprint*.55);
    float damp=1.-smoothstep(.04*reach,reach+band,h);
    float film=1.-smoothstep(-band,band+reach*.22,h-clamp(tide,-swell,swell));
    float wash=mix(damp,film,.34)*smoothstep(-.65,-.08,h);
    return fade*wash*exposure*(1.-clamp(vegetation,0.,1.))*(1.-smoothstep(.5,2.,footprint));
}
void nativeWetShore(vec3 p,float footprint,float vegetation,float exposure,inout vec3 base,inout vec3 surface) {
    float wet=nativeWashMargin(p,footprint,vegetation,exposure)*(1.-voxelFrame.groundResponse.w);
    base*=1.-.24*wet;
    surface.y=mix(surface.y,min(surface.y,.35),wet*.78);
}

// Preserve authored end points and coverage. Perturb only mixed substrate
// cells; the relief and the material boundary use the very same height field.
float nativeGroundHeightBlend(float weight,float relief,float footprint) {
    float blend=voxelFrame.groundResponse.x*(1.-smoothstep(.09,.48,footprint));
    return clamp(weight+blend*weight*(1.-weight)*clamp(1.65*relief,-1.,1.),0.,1.);
}
#endif
