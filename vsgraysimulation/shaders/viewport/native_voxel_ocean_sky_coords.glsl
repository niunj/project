#ifndef NATIVE_VOXEL_OCEAN_SKY_COORDS_GLSL
#define NATIVE_VOXEL_OCEAN_SKY_COORDS_GLSL

// Read just the required members from the shared frame buffer. Passing this
// payload to GLSL helpers would copy both arrays for each optical query.
#define NATIVE_OCEAN_FRAME voxelFrame.ocean

const float nativeOceanPi=3.14159265358979323846;

vec2 nativeOceanPrincipalAxes(vec2 chart) {
    float s=NATIVE_OCEAN_FRAME.curvature.z,c=NATIVE_OCEAN_FRAME.curvature.w;
    return vec2(c*chart.x-s*chart.y,s*chart.x+c*chart.y);
}

vec2 nativeOceanChartAxes(vec2 principal) {
    float s=NATIVE_OCEAN_FRAME.curvature.z,c=NATIVE_OCEAN_FRAME.curvature.w;
    return vec2(c*principal.x+s*principal.y,-s*principal.x+c*principal.y);
}

vec3 nativeOceanDatum(vec2 chart) {
    vec2 principal=nativeOceanPrincipalAxes(chart);
    vec2 curvature=max(NATIVE_OCEAN_FRAME.curvature.xy,vec2(0));
    vec2 gradient=-curvature*principal;
    vec2 datumSlope=NATIVE_OCEAN_FRAME.phases[0].zw;
    return vec3(NATIVE_OCEAN_FRAME.region.x+dot(datumSlope,chart)+.5*dot(gradient,principal),
                datumSlope+nativeOceanChartAxes(gradient));
}

vec3 nativeOceanSkyOrigin() {
    // Matches the cache cell in NativeOceanSky. Sky elevation is measured
    // from the chart's curved water surface, independently of observer height.
    vec2 chart=floor(voxelFrame.eye.xz/128.0+.5)*128.0;
    return vec3(chart.x,nativeOceanDatum(chart).x+.5,chart.y);
}

const float nativeOceanSkyMinElevation=-.085;

vec3 nativeOceanSkyRay(vec2 uv) {
    float azimuth=uv.x*(2.0*nativeOceanPi);
    float elevation=mix(nativeOceanSkyMinElevation,.5*nativeOceanPi,uv.y*uv.y);
    float horizontal=cos(elevation);
    return vec3(horizontal*cos(azimuth),sin(elevation),horizontal*sin(azimuth));
}

vec2 nativeOceanSkyUv(vec3 ray) {
    float azimuth=dot(ray.xz,ray.xz)>1.e-10?atan(ray.z,ray.x):0.0;
    float elevation=asin(clamp(ray.y,-1.0,1.0));
    float v=sqrt(clamp((elevation-nativeOceanSkyMinElevation)/(.5*nativeOceanPi-nativeOceanSkyMinElevation),0.0,1.0));
    return vec2(fract(azimuth/(2.0*nativeOceanPi)),v);
}

#endif
