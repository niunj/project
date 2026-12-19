#version 450
#extension GL_GOOGLE_include_directive : require
#include "planet_light.glsl"
#include "planet_cloud_shadow.glsl"
layout(set=0,binding=0) uniform sampler2D imagery;
layout(set=0,binding=1) uniform Windows { vec4 region[2]; vec4 sun; vec4 moon; vec4 lighting; vec4 advection; vec4 cloudProperties; } windows;
layout(location=0) in vec2 uv;
layout(location=1) in vec3 normalECEF;
layout(location=2) in vec3 positionECEF;
layout(location=3) in vec3 viewDirection;
layout(location=0) out vec4 color;

float globeCloudOpacity(vec3 normal) {
    vec4 properties=windows.cloudProperties;
    if(properties.x<=.001 || properties.w<=properties.z)return 0.;
    vec3 surface=normal*cloudRadius(normal);
    float height=properties.z+.46*(properties.w-properties.z);
    float density=cloudDensityAt(surface+normal*height,windows.advection,properties,12000.);
    float upper=cloudDensityAt(surface+normal*min(properties.w-.01*max(1.,properties.w-properties.z),height+260.0),
                               windows.advection,properties,16000.);
    float optical=properties.y*mix(.55,1.25,.5*density+.5*upper);
    // Keep the global shell soft at thumbnail scale.  Its density remains
    // available to the sensor/occlusion path; only the display coverage is
    // bounded to avoid white, cut-out cloud islands.
    return clamp(properties.x*(1.-exp(-max(0.,optical)*.095))*.88,0.,.86);
}

void main() {
    for(int i=0;i<2;++i) {
        vec4 r=windows.region[i]; // west, width, north, south in wrapped atlas coordinates
        if(fract(uv.x-r.x)<r.y && uv.y>=r.z && uv.y<r.w) discard;
    }
    vec3 n=normalize(normalECEF);
    vec3 albedo=max(texture(imagery,uv).rgb,vec3(0.));
    float sunMu=dot(n,windows.sun.xyz);
    float moonMu=dot(n,windows.moon.xyz);
    float day=smoothstep(-.08,.24,sunMu);
    float sunShadow=cloudVisibility(n,windows.sun.xyz,windows.advection,windows.cloudProperties);
    float moonShadow=cloudVisibility(n,windows.moon.xyz,windows.advection,windows.cloudProperties);
    vec3 direct=windows.sun.w>0.0 ?
        surfaceSun(n,windows.sun.xyz,windows.lighting.y)*sunShadow*max(sunMu,0.) : vec3(0.);
    vec3 lunar=surfaceMoon(n,windows.moon.xyz,windows.moon.w)*moonShadow*max(moonMu,0.);
    // A dim night receiver keeps the far side physically dark while leaving
    // enough linear range for authored city-light layers in future imagery.
    vec3 ambient=mix(vec3(.004,.006,.014),vec3(.065,.105,.19),day);
    vec3 radiance=albedo*(ambient+direct+lunar);

    float cloudOpacity=globeCloudOpacity(n);
    if(cloudOpacity>0.) {
        float cloudLight=smoothstep(-.18,.28,sunMu)*sunShadow;
        vec3 cloudRadiance=mix(vec3(.12,.17,.27),vec3(.67,.75,.86),cloudLight);
        radiance=mix(radiance,cloudRadiance,cloudOpacity);
    }

    // Cesium-style limb separation, kept in the same HDR linear space as the
    // surface. The additive term is narrow at the disk edge and is phase
    // driven, so the night limb remains blue rather than a white outline.
    float viewMu=clamp(dot(n,normalize(viewDirection)),0.,1.);
    float limb=pow(1.-viewMu,3.6);
    float phase=smoothstep(-.18,.36,sunMu);
    vec3 limbColor=mix(vec3(.015,.055,.18),vec3(.12,.42,.95),phase);
    radiance+=limbColor*limb*(.12+.38*phase);
    color=vec4(displayRadiance(radiance,windows.lighting.x),1.);
}
