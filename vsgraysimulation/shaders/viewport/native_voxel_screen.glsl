#ifndef VSGRAYSIM_NATIVE_SCREEN_LIGHTING_GLSL
#define VSGRAYSIM_NATIVE_SCREEN_LIGHTING_GLSL

#include "scene_depth_trace.glsl"

layout(local_size_x=8,local_size_y=8,local_size_z=1) in;
layout(std140,set=0,binding=0) uniform NativeScreenFrame {
    mat4 clipFromWorld;
    mat4 worldFromClip;
    vec4 eyeAndGiRange;
    vec4 reflectionRange;
    vec4 sun;
    vec4 incident;
} screenFrame;
layout(set=0,binding=1) uniform sampler2D sceneColor;
layout(set=0,binding=2) uniform sampler2D opaqueDepth;
layout(set=0,binding=3) uniform sampler2D scenePyramid;
layout(set=0,binding=4) uniform sampler2D normalAndRoughness;
layout(set=0,binding=5) uniform sampler2D diffuseResponse;
layout(set=0,binding=6) uniform sampler2D indirectFallback;
layout(set=0,binding=7) uniform sampler2D specularFallback;
layout(NATIVE_SCREEN_FORMAT,set=0,binding=8) uniform writeonly image2D screenedColor;


bool nativeScreenFinite(vec3 value) {return !any(isnan(value))&&!any(isinf(value));}
float nativeScreenLuma(vec3 value) {return dot(value,vec3(.2126,.7152,.0722));}

vec3 nativeScreenUnit(vec3 v,vec3 fallback) {
    float length2=dot(v,v);
    return length2>1.e-10?v*inversesqrt(length2):fallback;
}

vec3 nativeScreenPosition(ivec2 pixel,ivec2 size,float depth) {
    vec2 ndc=(vec2(pixel)+.5)*2.0/vec2(size)-1.0;
    vec4 world=screenFrame.worldFromClip*vec4(ndc,depth,1.0);
    return world.xyz/max(world.w,1.e-8);
}

float nativeScreenPixelSize(vec4 projected,ivec2 size) {
    mat4 clip=screenFrame.clipFromWorld;
    float vertical=length(vec3(clip[0].y,clip[1].y,clip[2].y));
    return max(.001,2.0*projected.w/(float(size.y)*max(.01,vertical)));
}

// Clip in homogeneous space so rays toward the observer stop at the near
// plane and offscreen directions fail smoothly through the fallback probes.
float nativeScreenClipPlane(float a,float b,float end) {
    return b>=0.0?end:min(end,max(0.0,a/max(a-b,1.e-8)));
}

bool nativeScreenClip(vec4 start,inout vec4 finish) {
    if(start.w<=0.0||start.z<=0.0||start.z>start.w||any(greaterThanEqual(abs(start.xy),vec2(start.w))))return false;
    float end=1.0;
    end=nativeScreenClipPlane(start.z,finish.z,end);
    end=nativeScreenClipPlane(start.w-start.z,finish.w-finish.z,end);
    end=nativeScreenClipPlane(start.w-start.x,finish.w-finish.x,end);
    end=nativeScreenClipPlane(start.w+start.x,finish.w+finish.x,end);
    end=nativeScreenClipPlane(start.w-start.y,finish.w-finish.y,end);
    end=nativeScreenClipPlane(start.w+start.y,finish.w+finish.y,end);
    finish=mix(start,finish,.9999*end);
    return end>.0001&&finish.w>0.0;
}

struct NativeScreenHit {
    ivec2 pixel;
    float depth;
    float confidence;
};

NativeScreenHit nativeScreenCast(ivec2 receiver,ivec2 size,vec3 point,vec3 normal,vec3 direction,
                                float contactBias,float range,int stepBudget,int pixelReach,int maximumMip,bool contact) {
    NativeScreenHit result=NativeScreenHit(ivec2(-1),0.0,0.0);
    if(dot(normal,direction)<=.015)return result;
    vec3 origin=point+normal*contactBias+direction*(contactBias*1.4);
    vec4 start=screenFrame.clipFromWorld*vec4(origin,1.0);
    vec4 finish=start+screenFrame.clipFromWorld*vec4(direction*range,0.0);
    if(!nativeScreenClip(start,finish))return result;

    float startDepth=start.z/start.w;
    float worldPixel=nativeScreenPixelSize(start,size);
    float tolerance=clamp(startDepth*worldPixel/max(.01,start.w)*.36,4.e-8,2.e-5);
    DepthTraceHit traced=traceSceneDepthBounded(opaqueDepth,scenePyramid,start,finish,stepBudget,pixelReach,tolerance,maximumMip);
    if(!traced.found)return result;
    if(all(equal(traced.pixel,receiver))) {
        vec4 offset=screenFrame.clipFromWorld*vec4(direction*(contactBias+worldPixel),0.0);
        vec4 retry=start+offset;
        if(retry.w>0.0&&dot(finish.xyz-retry.xyz,finish.xyz-start.xyz)>0.0)
            traced=traceSceneDepthBounded(opaqueDepth,scenePyramid,retry,finish,stepBudget,pixelReach,tolerance,maximumMip);
        if(!traced.found||all(equal(traced.pixel,receiver)))return result;
    }
    vec3 hitPoint=nativeScreenPosition(traced.pixel,size,traced.depth);
    if(!nativeScreenFinite(hitPoint))return result;
    vec4 hitClip=screenFrame.clipFromWorld*vec4(hitPoint,1);
    float uncertainty=nativeScreenPixelSize(hitClip,size);
    vec3 step=hitPoint-point;
    float along=dot(direction,step);
    if(along<contactBias*1.6||along>range+uncertainty)return result;
    float offset=length(step-direction*along);
    float allowedOffset=max(.045,uncertainty*2.3+contactBias);
    if(offset>=allowedOffset)return result;
    vec3 rawNormal=texelFetch(normalAndRoughness,traced.pixel,0).xyz;
    if(dot(rawNormal,rawNormal)<.20)return result;
    float facing=dot(nativeScreenUnit(rawNormal,normal),-direction);
    // Shadow blockers need not face the receiver. Reject nearly
    // coplanar samples above the same plane to avoid acne.
    if(contact) {
        if(dot(normal,step)<max(.0015,uncertainty*.38))return result;
        facing=1.;
    }
    if(facing<=.04)return result;

    vec2 uv=(vec2(traced.pixel)+.5)/vec2(size);
    vec2 edge=min(uv,1.0-uv);
    float coverage=smoothstep(0.0,.065,min(edge.x,edge.y));
    result.pixel=traced.pixel;result.depth=traced.depth;
    // Fade a marginal depth hit back to world-space lighting before it
    // falls outside the ray footprint on the next frame.
    float footprint=1.0-smoothstep(.65*allowedOffset,allowedOffset,offset);
    result.confidence=coverage*footprint*smoothstep(.04,.31,facing)*(1.0-smoothstep(.62,.99,along/range));
    return result;
}

vec3 nativeBoundRadiance(vec3 radiance,float limit) {
    if(!nativeScreenFinite(radiance))return vec3(0);
    vec3 light=max(vec3(0),radiance);
    return light*min(1.0,limit/max(.0001,max(max(light.r,light.g),light.b)));
}

vec3 nativeDiffuseSource(ivec2 samplePixel,float limit) {
    vec3 color=texelFetch(sceneColor,samplePixel,0).rgb;
    vec3 reflective=texelFetch(specularFallback,samplePixel,0).rgb;
    return nativeBoundRadiance(color-reflective,limit);
}

vec3 nativeSpecularRay(NativeScreenHit hit,ivec2 receiver,ivec2 size,float roughness,float limit,
                       bool wet,out float support) {
    vec3 centre=nativeBoundRadiance(texelFetch(sceneColor,hit.pixel,0).rgb,limit);
    float width=max(8.0,length(vec2(hit.pixel-receiver))*.18)*roughness*roughness;
    float footprintBlend=wet?1.:smoothstep(.24,1.15,width);
    support=1.0;
    if(footprintBlend<=0.0)return centre;
    int footprint=int(clamp(floor(width+.5),1.0,6.0));
    vec3 centralNormal=texelFetch(normalAndRoughness,hit.pixel,0).xyz;
    const ivec2 taps[8]=ivec2[8](ivec2(1,0),ivec2(-1,0),ivec2(0,1),ivec2(0,-1),
        ivec2(1,1),ivec2(-1,-1),ivec2(1,-1),ivec2(-1,1));
    const float tapWeight=.27;
    vec3 color=centre;
    float weight=1.0;
    for(int i=0;i<(wet?8:4);++i) {
        ivec2 tap=hit.pixel+taps[i]*footprint;
        if(any(lessThan(tap,ivec2(0)))||any(greaterThanEqual(tap,size)))continue;
        float depth=texelFetch(opaqueDepth,tap,0).r;
        if(depth<=0.)continue;
        float dz=abs(depth-hit.depth)/max(hit.depth,4.e-6);
        if(dz>(wet?.035:.015))continue;
        float cosine=dot(texelFetch(normalAndRoughness,tap,0).xyz,centralNormal);
        float w=tapWeight;
        if(wet) {
            w=(i<4?.60:.34)*smoothstep(.60,.96,cosine)*(1.-smoothstep(.006,.035,dz));
        } else if(cosine<.78)continue;
        color+=w*nativeBoundRadiance(texelFetch(sceneColor,tap,0).rgb,limit);
        weight+=w;
    }
    if(wet) {
        // A partially observed lobe blends back to probe radiance. Do
        // not expand a single hot source texel over the whole footprint.
        support=smoothstep(.0,3.76,weight-1.);
        return color/weight;
    }
    // An isolated bright texel has weak support for a broad reflection.
    // Uncovered taps retain the world-space lobe rather than leaking the
    // colour of unrelated depth layers across the source boundary.
    support=mix(1.0,min(1.0,weight/(1.0+4.0*tapWeight)),footprintBlend);
    return mix(centre,color/weight,footprintBlend);
}

vec3 nativeSpecularCorrection(ivec2 pixel,ivec2 size,vec3 point,vec3 normal,vec3 view,float roughness,float bias,
                              vec3 response,vec3 fallback,float limit,bool wet) {
    if(roughness>=.70||nativeScreenLuma(response)<.003)return vec3(0);
    vec3 ray=reflect(-view,normal);
    float range=screenFrame.reflectionRange.x*mix(1.0,.35,roughness);
    int pixelReach=clamp(max(size.x,size.y)/4,180,768);
    NativeScreenHit hit=nativeScreenCast(pixel,size,point,normal,ray,bias,range,96,pixelReach,5,false);
    if(hit.confidence<=0.0)return vec3(0);
    float support;
    vec3 reflected=response*nativeSpecularRay(hit,pixel,size,roughness,limit,wet,support);
    float strength=hit.confidence*support*(1.0-smoothstep(.28,.70,roughness));
    return strength*(reflected-fallback);
}

// Integrate only the new projected solid angle covered at each radius.
// Rotating a pair of binary rays across a planar wall creates arcs wherever
// either ray meets the floor. A fixed set of horizon sectors is continuous
// along planar receivers, and also supplies the contact visibility term.
vec3 nativeHorizonTransport(ivec2 px,ivec2 size,vec3 p,vec3 n,float pitch,
                            vec3 response,vec3 fallback,float limit) {
    const ivec2 axes[8]=ivec2[8](ivec2(1,0),ivec2(1,1),ivec2(0,1),ivec2(-1,1),
        ivec2(-1,0),ivec2(-1,-1),ivec2(0,-1),ivec2(1,-1));
    const int spans[6]=int[6](2,5,11,22,43,79);
    float range=screenFrame.eyeAndGiRange.w;
    float contactRadius=clamp(.18+pitch*11.,.18,.85);
    vec3 replacement=vec3(0);
    for(int i=0;i<8;++i) {
        float horizon=0.;
        for(int k=0;k<6;++k) {
            ivec2 q=px+axes[i]*spans[k];
            if(any(lessThan(q,ivec2(0)))||any(greaterThanEqual(q,size)))break;
            float depth=texelFetch(opaqueDepth,q,0).r;
            if(depth<=0.)continue;
            vec3 delta=nativeScreenPosition(q,size,depth)-p;
            float d=length(delta);
            if(d>=range||d<.0002)continue;
            vec3 ray=delta/d;
            float elevation=clamp(dot(n,ray)-max(.0008,.27*pitch)/d,0.,1.);
            float sector=elevation*elevation*(1.-smoothstep(.29,1.,d/range));
            if(sector<=horizon)continue;
            vec3 sourceNormal=texelFetch(normalAndRoughness,q,0).xyz;
            if(dot(sourceNormal,sourceNormal)<.2)continue;
            float contact=1.-smoothstep(.25,1.,d/contactRadius);
            float facing=smoothstep(.015,.38,-dot(ray,sourceNormal));
            float accepted=(sector-horizon)*mix(.52*facing,.88,contact);
            // The source already includes its own direct and indirect light.
            // Specular highlights must not become diffuse emitters.
            vec3 incoming=nativeDiffuseSource(q,limit)*facing;
            replacement+=accepted*(response*incoming-fallback);
            horizon=sector;
        }
    }
    return replacement*.125;
}

void main() {
    ivec2 pixel=ivec2(gl_GlobalInvocationID.xy);
    ivec2 size=imageSize(screenedColor);
    if(any(greaterThanEqual(pixel,size)))return;
    vec4 color=texelFetch(sceneColor,pixel,0);
    uint layer=uint(screenFrame.reflectionRange.y);
    vec3 isolated=vec3(0);
    vec4 frame=texelFetch(normalAndRoughness,pixel,0);
    float depth=texelFetch(opaqueDepth,pixel,0).r;
    if(depth>0.0&&dot(frame.xyz,frame.xyz)>=.20&&nativeScreenFinite(color.rgb)) {
        vec3 normal=nativeScreenUnit(frame.xyz,vec3(0,1,0));
        bool wet=frame.w>1.5;
        float roughness=clamp(wet?frame.w-2.:abs(frame.w),.04,1.0);
        vec3 point=nativeScreenPosition(pixel,size,depth);
        if(nativeScreenFinite(point)) {
            vec3 view=nativeScreenUnit(screenFrame.eyeAndGiRange.xyz-point,normal);
            vec4 projected=screenFrame.clipFromWorld*vec4(point,1.0);
            float worldPixel=nativeScreenPixelSize(projected,size);
            float bias=clamp(worldPixel*.55,.009,.28);
            vec4 diffuse=texelFetch(diffuseResponse,pixel,0);
            vec4 cachedDiffuse=texelFetch(indirectFallback,pixel,0);
            vec4 cachedSpecular=texelFetch(specularFallback,pixel,0);
            vec3 specularResponse=vec3(diffuse.a,cachedDiffuse.a,cachedSpecular.a);
            float limit=min(1024.0,max(8.0,5.0*nativeScreenLuma(color.rgb)));
            vec3 indirect=vec3(0);
            vec3 reflection=vec3(0);
            // Coarse dry ground already has a world-space irradiance estimate.
            // Fade the short-range correction as the receiver footprint
            // grows. The cutoff does not apply to wet ground or solid details.
            float diffuseTrace=1.0;
            if(frame.w<0.0||wet) {
                float coarseFade=smoothstep(.14,.30,worldPixel);
                float roughFade=smoothstep(.66,.76,roughness)*smoothstep(.055,.135,worldPixel);
                diffuseTrace=1.0-max(coarseFade,roughFade);
            }
            // Use the same scale across the two sides of a wall/ground
            // junction. Cap the correction by incident diffuse sunlight so
            // emitting surfaces and night-time lighting do not cast dark halos.
            float nearWeight=1.-smoothstep(.035,.092,worldPixel);
            if(layer==0u&&nearWeight>0.&&screenFrame.sun.w<.5&&screenFrame.sun.y>.015&&
               nativeScreenLuma(screenFrame.incident.rgb)>0.) {
                float cosine=dot(normal,screenFrame.sun.xyz);
                if(cosine>.12) {
                    float reach=clamp(worldPixel*32.,.19,1.2);
                    NativeScreenHit contact=nativeScreenCast(pixel,size,point,normal,screenFrame.sun.xyz,
                        clamp(worldPixel*.84,.002,.026),reach,18,38,2,true);
                    float weight=contact.confidence*smoothstep(.12,.48,cosine)*nearWeight;
                    vec3 lit=max(vec3(0),color.rgb-cachedDiffuse.rgb-cachedSpecular.rgb);
                    vec3 solar=diffuse.rgb*screenFrame.incident.rgb*(cosine/3.14159265);
                    color.rgb-=min(lit,max(vec3(0.),solar))*(.68*weight);
                }
            }
            if(layer!=3u&&diffuseTrace>0.&&nativeScreenLuma(diffuse.rgb)>.003)
                indirect+=diffuseTrace*nativeHorizonTransport(pixel,size,point,normal,worldPixel,
                    diffuse.rgb,cachedDiffuse.rgb,min(48.,limit));
            if(layer!=2u)reflection=nativeSpecularCorrection(pixel,size,point,normal,view,roughness,bias,specularResponse,cachedSpecular.rgb,limit,wet);
            // Replace the corresponding probe contribution only for rays with
            // trustworthy screen geometry. Direct light, emissive and the
            // atmospheric source stay in the original HDR radiance.
            color.rgb=max(vec3(0),color.rgb+indirect+reflection);
            if(layer==2u)isolated=max(vec3(0),cachedDiffuse.rgb+indirect);
            if(layer==3u)isolated=max(vec3(0),cachedSpecular.rgb+reflection);
        }
    }
    imageStore(screenedColor,pixel,layer==0u?color:vec4(isolated,color.a));
}

#endif
