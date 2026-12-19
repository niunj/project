#version 450
#extension GL_GOOGLE_include_directive : require
#include "planet_cloud_shadow.glsl"
#include "surface_cloud_shadow.glsl"
#include "planet_light.glsl"
#include "../earth_atmosphere_optics.glsl"
#include "marine_fog.glsl"
#include "terrain_weather.glsl"
#include "terrain_layers.glsl"
#include "sky_lighting.glsl"
#include "directional_shadow.glsl"
#include "local_irradiance.glsl"
#include "local_reflection.glsl"
layout(set=0,binding=0) uniform Terrain {
    vec4 advection,sun,moon,properties;
    mat4 frame;
    vec4 eyeAtmosphere,horizonTurbidity,display,zenithContext,workingRegion,marine,geometryLighting;
} terrain;
layout(set=0,binding=1) uniform sampler2D albedo;
layout(set=0,binding=19) uniform AlbedoRegion {vec4 transform;} albedoRegion;
layout(set=0,binding=9) uniform sampler2D pinnedAlbedo;
layout(set=0,binding=10) uniform sampler2D airTransmission;
layout(set=0,binding=11) uniform sampler2D materialDetail;
layout(set=0,binding=12) uniform sampler2DArray skyLighting;
layout(set=0,binding=13) uniform SkyLightingState {vec4 state, eye;} skyProbe;
layout(set=0,binding=20) uniform sampler2D surfaceCloudShadow;
layout(set=0,binding=21) uniform CloudShadowChart {SurfaceCloudShadowChart value;} cloudShadow;
layout(set=2,binding=0) uniform sampler2DArray localIrradiance;
layout(set=2,binding=1) uniform LocalLighting {LocalIrradianceState value;} localLight;
layout(set=2,binding=2) uniform sampler2D localReflectionCapture;
layout(set=2,binding=3) uniform sampler2DArray localReflection;
layout(set=2,binding=4) uniform SpecularProbe {LocalReflectionState value;} specularProbe;
layout(location=0) in vec3 normalECEF;
layout(location=1) in vec3 positionECEF;
layout(location=2) in vec2 uv;
layout(location=3) in vec3 viewPosition;
layout(location=4) flat in vec3 viewSun;
layout(location=5) flat in vec3 viewMoon;
layout(location=6) in vec3 localPosition;
layout(location=0) out vec4 color;
layout(location=1) out vec4 wetSurface;

// The view already renders depth cascades for the opaque scene. Use the same
// light and cascades on the local terrain, in view space to avoid ECEF rounding.
layout(set=1,binding=0) uniform GeometryLights {vec4 data[64];} geometryLights;
layout(set=1,binding=2) uniform texture2DArray geometryDepth;
layout(set=1,binding=3) uniform sampler geometryNearest;

float geometryVisibility(vec3 direction,vec3 receiverNormal) {
    float distanceFade=1.-smoothstep(1200.,1800.,-viewPosition.z);
    if(terrain.geometryLighting.x<.5 || distanceFade<=0.)return 1.;
    int entry=1+int(geometryLights.data[0].x);
    int layer=0;
    int lightCount=int(geometryLights.data[0].y);
    for(int light=0;light<lightCount && entry+2<64;++light) {
        vec3 towardsLight=-geometryLights.data[entry+1].xyz;
        int cascadeCount=int(geometryLights.data[entry+2].x);
        float lightRadius=clamp(geometryLights.data[entry+2].y,.001,.015);
        entry+=3;
        if(cascadeCount>0 && dot(towardsLight,normalize(direction))>.999) {
            ivec3 size=textureSize(sampler2DArray(geometryDepth,geometryNearest),0);
            vec2 stepSize=1./vec2(size.xy);
            float coverage=0.;
            float remaining=1.;
            for(int cascade=0;cascade<cascadeCount && layer+cascade<size.z;++cascade) {
                int matrix=entry+cascade*8;
                if(matrix+7>=64)break;
                vec3 p=(mat4(geometryLights.data[matrix],geometryLights.data[matrix+1],
                             geometryLights.data[matrix+2],geometryLights.data[matrix+3])*
                        vec4(viewPosition,1.)).xyz;
                vec2 edge=min(p.xy,1.-p.xy);
                float border=min(edge.x,edge.y);
                if(border<=0. || p.z<=0. || p.z>=1.)continue;
                float weight=smoothstep(0.,.025,border)*remaining;
                if(terrain.geometryLighting.w>.5) {
                    mat4 toEye=mat4(geometryLights.data[matrix+4],geometryLights.data[matrix+5],
                                    geometryLights.data[matrix+6],geometryLights.data[matrix+7]);
                    coverage+=directionalShadowCascade(geometryDepth,geometryNearest,
                        layer+cascade,p,toEye,receiverNormal,lightRadius,.065)*weight;
                    remaining-=weight;
                    if(remaining<.001)break;
                    continue;
                }
                // Every depth tap represents a different point on the ground
                // plane. Compare at that tap's receiver depth, not at the centre.
                vec3 depthAxis=geometryLights.data[matrix+6].xyz;
                float receiverDepth=dot(receiverNormal,depthAxis);
                if(abs(receiverDepth)<1.e-5)continue;
                vec2 slope=-vec2(dot(receiverNormal,geometryLights.data[matrix+4].xyz),
                                 dot(receiverNormal,geometryLights.data[matrix+5].xyz))/receiverDepth;
                float tolerance=.065/max(length(depthAxis),1.);
                vec2 texel=p.xy*vec2(size.xy)-.5;
                ivec2 base=ivec2(floor(texel));
                vec2 blend=fract(texel);
                float blocked=0.;
                for(int y=0;y<2;++y)for(int x=0;x<2;++x){
                    ivec2 tap=clamp(base+ivec2(x,y),ivec2(0),size.xy-1);
                    vec2 offset=(vec2(tap)+.5)*stepSize-p.xy;
                    float depth=texelFetch(sampler2DArray(geometryDepth,geometryNearest),
                                           ivec3(tap,layer+cascade),0).r;
                    float tapWeight=(x==0?1.-blend.x:blend.x)*(y==0?1.-blend.y:blend.y);
                    blocked+=tapWeight*step(p.z+dot(slope,offset)+tolerance,depth);
                }
                coverage+=blocked*weight;
                remaining-=weight;
                if(remaining<.001)break;
            }
            return 1.-coverage*distanceFade;
        }
        entry+=cascadeCount*8;
        layer+=cascadeCount;
    }
    return 1.;
}

void main() {
    vec3 n=normalize(normalECEF);
    vec3 up=earthAirUp(positionECEF);
    float height=max(0.,earthAirHeight(positionECEF));
    float footprint=length(fwidth(positionECEF));
    vec3 groundDx=dFdx(localPosition),groundDy=dFdy(localPosition);
    float groundFootprint=max(length(groundDx),length(groundDy));
    float turbidity=terrain.horizonTurbidity.w;
    float sunMu=dot(up,terrain.sun.xyz);
    bool air=terrain.eyeAtmosphere.w>.5;
    float daylight=smoothstep(-.106,.14,sunMu);
    float lunar=earthDisplayMoon(terrain.moon.w,sunMu);
    vec3 receiverNormal=cross(dFdx(viewPosition),dFdy(viewPosition));
    receiverNormal*=inversesqrt(max(dot(receiverNormal,receiverNormal),1.e-16));
    if(terrain.geometryLighting.y>.5){
        color=vec4(vec3(geometryVisibility(daylight>.05?viewSun:viewMoon,receiverNormal)),1.);
        return;
    }
    vec3 lunarBeam=vec3(0.);
    if(lunar>1.e-5)lunarBeam=lunar*earthDiskTransmission(airTransmission,height,dot(up,terrain.moon.xyz),air);
    vec3 light=vec3(.20,.26,.338)*daylight+vec3(.00013)+lunarBeam*.23;
    float skyView=mix(1.,.5+.5*max(0.,dot(n,up)),terrain.display.w);
    light=mix(light,vec3(.135)*daylight*skyView+vec3(.00013)+lunarBeam*.23,terrain.sun.w);
    bool sharedSky=skyProbe.state.y>.5;
    if(sharedSky)light=vec3(0.);
    if(dot(n,terrain.sun.xyz)>0.) {
        float weight;
        float cloud=lookupSurfaceCloudShadow(surfaceCloudShadow,cloudShadow.value,positionECEF,false,weight);
        if(weight<.9999)cloud=mix(cloudVisibilityFromPoint(positionECEF,terrain.sun.xyz,terrain.advection,terrain.properties,footprint),cloud,weight);
        float visibility=cloud*geometryVisibility(viewSun,receiverNormal);
        light+=earthDiskTransmission(airTransmission,height,sunMu,air)*dot(n,terrain.sun.xyz)*visibility*
               mix(1.,mix(.35,.06,terrain.display.w),terrain.sun.w);
    }
    if(lunar>1.e-5 && dot(n,terrain.moon.xyz)>0.) {
        float weight;
        float cloud=lookupSurfaceCloudShadow(surfaceCloudShadow,cloudShadow.value,positionECEF,true,weight);
        if(weight<.9999)cloud=mix(cloudVisibilityFromPoint(positionECEF,terrain.moon.xyz,terrain.advection,terrain.properties,footprint),cloud,weight);
        float visibility=cloud*geometryVisibility(viewMoon,receiverNormal);
        light+=lunarBeam*dot(n,terrain.moon.xyz)*visibility;
    }
    vec3 reflectance=texture(albedo,uv*albedoRegion.transform.xy+albedoRegion.transform.zw).rgb;
    if(terrain.zenithContext.w>0.) {
        // Retain the original atlas throughout the authoritative region.
        // Fade its clamped edge into the continuation only outside the ROI.
        vec2 localUV=(uv-terrain.workingRegion.xy)/terrain.workingRegion.zw;
        vec2 outside=max(abs(localUV-.5)-.5,vec2(0.));
        float weight=1.-smoothstep(0.,.045,max(outside.x,outside.y));
        reflectance=mix(reflectance,texture(pinnedAlbedo,localUV).rgb,weight);
    }
    if(terrain.zenithContext.w>0. && air) {
        float edge=max(abs(uv.x-.5),abs(uv.y-.5));
        reflectance=mix(reflectance,vec3(.028,.035,.040),smoothstep(.38,.50,edge));
    }
    // The orbital imagery is a display product with its own colour grading.
    // Map it into the diffuse reflectance range before applying irradiance.
    const float imageryReflectanceScale=.40;
    TerrainLayers layers=TerrainLayers(reflectance,.86,0.,0.);
    if(terrain.geometryLighting.z>.5&&groundFootprint<1.3&&length(viewPosition)<145.){
        const vec2 detailScale=vec2(.125,.119);
        vec3 grain=textureGrad(materialDetail,localPosition.xz*detailScale,
                               groundDx.xz*detailScale,groundDy.xz*detailScale).rgb;
        layers=terrainLayers(reflectance,grain,1.-max(0.,dot(n,up)),
                             length(viewPosition),groundFootprint);
    }
    reflectance=layers.albedo;
    vec4 appearance=vec4(reflectance,0.);
    if(terrain.display.y>0. || terrain.display.z>0.) {
        // Near the ground, absolute ECEF varying precision is coarser than
        // one pixel on the surface. Estimate angular derivatives in view space.
        float range=max(length(viewPosition),1.);
        vec3 viewRay=viewPosition/range;
        float incidence=abs(dot(positionECEF-terrain.eyeAtmosphere.xyz,up))/range;
        float weatherFootprint=range*length(fwidth(viewRay))/max(.09,incidence);
        appearance=groundWeather(reflectance,positionECEF,n,up,weatherFootprint,terrain.display.y,terrain.display.z);
    }
    reflectance=appearance.rgb;
    vec3 rgb=reflectance*light*(imageryReflectanceScale*EARTH_AIR_SOLAR_SCALE/3.14159265359);
    float grazing=pow(1.-max(0.,dot(n,normalize(terrain.eyeAtmosphere.xyz-positionECEF))),5.);
    vec3 groundArea=cross(groundDx,groundDy);
    float area=max(length(groundArea),1.e-8);
    vec3 groundNormal=groundArea/area;
    vec3 surfaceGradient=(dFdx(layers.height)*cross(groundDy,groundNormal)+
                           dFdy(layers.height)*cross(groundNormal,groundDx))/area;
    vec3 shadedNormal=normalize(n-mat3(terrain.frame)*clamp(surfaceGradient,vec3(-.38),vec3(.38)));
    float relief=dot(shadedNormal-n,terrain.sun.xyz);
    rgb*=1.+relief*daylight*(1.-.8*terrain.sun.w)*smoothstep(0.,.32,dot(n,terrain.sun.xyz));
    vec4 wetReflection=vec4(0.);
    float wetRoughness=1.;
    if(sharedSky) {
        mat3 worldToSky=transpose(skyProbeBasis(skyProbe.eye.xyz));
        vec3 N=worldToSky*shadedNormal;
        vec3 V=worldToSky*normalize(terrain.eyeAtmosphere.xyz-positionECEF);
        mat3 worldToView=transpose(mat3(localLight.value.sceneToWorld)*mat3(localLight.value.viewToScene));
        LocalIrradiance indirect=localIrradianceSample(localIrradiance,localLight.value,viewPosition,
                                                    worldToView*shadedNormal,worldToView*n);
        rgb+=reflectance*imageryReflectanceScale*(skyDiffuse(skyLighting,N)*indirect.skyTransmission+indirect.bounce);
        if(appearance.w>0.) {
            // Pooled water levels out the fine grain. Damp soil retains a
            // wider lobe than a continuous film, especially near the eye.
            float pooled=smoothstep(.19,.70,appearance.w);
            vec3 coatNormal=normalize(mix(N,worldToSky*n,pooled*.85));
            float roughness=mix(.36,.095,pooled);
            wetRoughness=roughness;
            float nv=max(dot(coatNormal,V),0.);
            float fresnel=.0204+.9796*pow(1.-nv,5.);
            vec3 ray=reflect(-V,coatNormal);
            vec3 reflected=skySpecular(skyLighting,ray,roughness);
            vec3 viewRay=transpose(mat3(specularProbe.value.viewToScene))*
                transpose(mat3(specularProbe.value.sceneToWorld))*transpose(worldToSky)*ray;
            reflected=localSpecularRadiance(localReflectionCapture,localReflection,specularProbe.value,
                                            viewPosition,viewRay,roughness,reflected);
            vec3 gain=skySpecularFactor(skyLighting,vec3(.0204),nv,roughness)*appearance.w;
            wetReflection=vec4(reflected*gain,gain.r);
            rgb=rgb*(1.-fresnel*appearance.w)+wetReflection.rgb;
        }
    } else {
        rgb+=appearance.w*(.008+(.08+.06*(.86-layers.roughness))*grazing)*terrain.horizonTurbidity.rgb;
    }
    if(air) {
        vec3 offset=positionECEF-terrain.eyeAtmosphere.xyz;
        float distance=length(offset);
        EarthAirPath path=earthAirPath(airTransmission,terrain.eyeAtmosphere.xyz,offset/max(distance,1.),distance,
                         terrain.sun.xyz,terrain.moon.xyz,terrain.moon.w,turbidity);
        // The low-range imagery needs a restrained veiling-luminance mapping
        // on downward views. Keep the atmospheric extinction and the shallow
        // horizon rays intact, while recovering ground colour through the
        // shorter, steep air column. All weights vary continuously in angle.
        float down=max(0.,-dot(offset/max(distance,1.),earthAirUp(terrain.eyeAtmosphere.xyz)));
        float clearGround=smoothstep(.055,.42,down);
        float skyLuminance=dot(path.radiance,vec3(.2126,.7152,.0722));
        vec3 veil=mix(path.radiance,vec3(skyLuminance),.28*clearGround);
        veil=mix(veil,mix(veil,vec3(dot(veil,vec3(.2126,.7152,.0722))),.86)*.35,terrain.sun.w);
        veil*=mix(1.,.36,clearGround);
        rgb=rgb*path.transmission+veil;
        wetReflection*=vec4(path.transmission,dot(path.transmission,vec3(.2126,.7152,.0722)));
    }
    if(terrain.marine.w>.5){float wet=1.-smoothstep(.15,1.5,max(0.,height-terrain.marine.z));if(terrain.marine.w<1.5)rgb*=1.-.18*wet;rgb=marineFog(rgb,length(positionECEF-terrain.eyeAtmosphere.xyz),earthAirHeight(terrain.eyeAtmosphere.xyz)-terrain.marine.z,height-terrain.marine.z,terrain.marine.xy,terrain.horizonTurbidity.rgb);}
    wetSurface=wetReflection;
    color=vec4(displayRadiance(rgb,terrain.display.x),wetReflection.a>0. && linearSceneColor!=0u ? -wetRoughness : 1.);
}
