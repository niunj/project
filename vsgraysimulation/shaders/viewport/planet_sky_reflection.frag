#version 450
#extension GL_GOOGLE_include_directive : require
#include "planet_shell.glsl"
#include "../earth_atmosphere_optics.glsl"
#include "../env/sky_weather.glsl"
#include "../env/sky_scattering_table.glsl"
#include "weather_reflection.glsl"
#include "marine_fog.glsl"
layout(set=0,binding=9) uniform sampler2D airTransmission;
layout(set=0,binding=16) uniform sampler3D atmosphericScattering;
layout(constant_id=0) const uint sharedSkyModel=1u;
layout(location=2) in vec2 probeUV;
void main(){
    vec3 eye=w.eyeCover.xyz*6378137.,ray=reflectionDirection(probeUV,eye),up=earthAirUp(eye);
    float h=earthAirHeight(eye),r=length(eye),radius=r+EARTH_AIR_TOP-h;
    float b=dot(eye,ray),range=max(1.,-b+sqrt(max(0.,b*b+radius*radius-r*r)));
    vec3 radiance=vec3(0);
    float skyOpacity=0.;
    if(w.air.x>.5){
        float rayUp=dot(ray,up),sunUp=dot(up,w.sunWind.xyz),sunCosine=dot(ray,w.sunWind.xyz);
        vec2 bodyUp=clamp(vec2(sunUp,dot(up,w.moon.xyz)),-1.,1.);
        if(sharedSkyModel!=0u) {
            if(h<EARTH_AIR_TOP)radiance=skyAtmosphereRadiance(atmosphericScattering,max(h,0.),rayUp,sunUp,sunCosine,
                bodyUp.y,dot(ray,w.moon.xyz),w.moon.w,dot(w.sunWind.xyz,w.sunWind.xyz)>.5);
        }else{
            radiance=earthAirPath(airTransmission,eye,ray,range,w.sunWind.xyz,w.moon.xyz,w.moon.w,w.lighting.y).radiance;
        }
        radiance=skyAirDisplay(radiance,rayUp,sunUp,sunCosine,h);
        float belowCloud=1.-smoothstep(max(w.optics.z,0.),max(w.optics.z,0.)+1450.,h);
        float overcast=w.air.y*belowCloud;
        float precipitation=clamp(w.detail.w,0.,1.);
        float haze=0.;
        if(sharedSkyModel!=0u&&w.fog.x>0.) {
            haze=clamp(3.912*650.*(1./max(100.,w.fog.x)-1./24000.),0.,.75)*exp(-max(h,0.)/1150.);
        }
        if(sharedSkyModel!=0u)precipitation=clamp(precipitation+w.fog.w,0.,1.)*belowCloud;
        if(overcast>0.||haze>0.){
            vec2 transmission=skyWeatherTransmission(rayUp,vec3(haze,overcast,precipitation));
            radiance=skyWeatherRadiance(radiance,rayUp,vec2(sunCosine,dot(ray,w.moon.xyz)),
                vec3(degrees(asin(bodyUp)),w.moon.w),precipitation,transmission);
            if(sharedSkyModel!=0u)skyOpacity=1.-transmission.y;
        }
    }
    if(sharedSkyModel==0u&&w.fog.x>0.)
        radiance=marineFog(radiance,range,max(0.,h-w.fog.z),max(0.,earthAirHeight(eye+ray*range)-w.fog.z),w.fog.xy,w.fogLight.rgb);
    // Resolved clouds multiply the remaining transmission in the next pass.
    color=vec4(radiance,skyOpacity);
}
