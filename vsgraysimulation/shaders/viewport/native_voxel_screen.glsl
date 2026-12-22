#ifndef VSGRAYSIM_NATIVE_SCREEN_LIGHTING_GLSL
#define VSGRAYSIM_NATIVE_SCREEN_LIGHTING_GLSL

#include "scene_depth_trace.glsl"
#include "native_voxel_deferred.glsl"

layout(local_size_x=8,local_size_y=8,local_size_z=1) in;
#include "native_voxel_world_frame.glsl"
layout(set=0,binding=16) uniform sampler3D worldTransport;
layout(set=0,binding=1) uniform sampler2D sceneColor;
layout(set=0,binding=2) uniform sampler2D opaqueDepth;
layout(set=0,binding=3) uniform sampler2D scenePyramid;
layout(set=0,binding=4) uniform sampler2D normalAndRoughness;
layout(set=0,binding=5) uniform sampler2D diffuseResponse;
layout(set=0,binding=6) uniform sampler2D indirectFallback;
layout(set=0,binding=7) uniform sampler2D specularFallback;
layout(NATIVE_SCREEN_FORMAT,set=0,binding=8) uniform writeonly image2D screenedColor;
layout(set=0,binding=9) uniform sampler2D receiverMotion;
layout(set=0,binding=10) uniform usampler2D receiverId;
layout(set=0,binding=13) uniform usampler2D solarMaterial;
layout(set=0,binding=14) uniform sampler2D priorBounce;
layout(rgba16f,set=0,binding=15) uniform writeonly image2D nextBounce;
layout(set=0,binding=11) uniform usampler2D priorSectors;
layout(rgba32ui,set=0,binding=12) uniform writeonly uimage2D nextSectors;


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

// Decode the external material after final visibility. Scene colour still
// contains direct solar diffuse for neighbouring receivers to gather.
vec3 nativeLightClosure(uvec4 code,vec3 point,vec3 n,vec3 v,float roughness,bool diffuseOnly) {
    vec3 f0=vec3(uvec3(code.y,code.y>>10u,code.y>>20u)&1023u)/1023.;
    f0*=f0;
    vec3 f90=unpackUnorm4x8(code.z).rgb;
    vec4 pigment=unpackUnorm4x8(code.w);
    vec3 diffuse=pigment.rgb*pigment.rgb/3.14159265;
    float dielectric=mix(.04,.0204,float(code.y>>30u)/3.);
    float r2=roughness*roughness,nv=max(.001,dot(n,v));
    vec3 result=vec3(0);
    // Slot zero is reserved for directional specular. Cull finite lights
    // before evaluating the half-vector or the GGX distribution.
    for(uint j=diffuseOnly?1u:0u;j<=screenFrame.lampInfo.x;++j) {
        vec3 direction,flux;
        if(j==0u) {
            if(code.x==0u)continue;
            direction=screenFrame.sun.xyz;
            flux=nativeIncidentValue(code.x);
        } else {
            vec4 lamp=screenFrame.lamps[2u*j-2u],energy=screenFrame.lamps[2u*j-1u];
            vec3 d=lamp.xyz-point;
            float d2=dot(d,d);
            if(d2<=1.e-12||d2>=energy.w*energy.w)continue;
            float r=sqrt(d2);
            direction=d/r;
            flux=energy.rgb*((1.-smoothstep(.8,1.,r/energy.w))/max(lamp.w*lamp.w,d2));
        }
        float nl=dot(n,direction);
        if(nl<=0.)continue;
        vec3 h=nativeScreenUnit(v+direction,n);
        float a=1.-clamp(dot(v,h),0.,1.);
        float edge=a*a*a*a*a;
        vec3 brdf=j==0u?vec3(0):diffuse*(1.-pigment.w*mix(dielectric,1.,edge));
        if(!diffuseOnly)brdf+=mix(f0,f90,edge)*nativeGgxDistributionVisibility(max(0.,dot(n,h)),nv,nl,r2*r2);
        result+=brdf*flux*nl;
    }
    return result;
}

// A 2x2 cell has one writer. Validate the exact owner of that sample,
// including prior depth and normal, before accepting any bounced light.
vec3 nativeReturnRadiance(ivec2 p,ivec2 size,vec3 n,vec3 source) {
    vec4 mv=texelFetch(receiverMotion,p,0);
    if(mv.w<=0.||mv.z<=0.)return vec3(0);
    vec2 delta=mv.xy*vec2(size);
    if(dot(delta,delta)>144.)return vec3(0);
    ivec2 q=ivec2(round((vec2(p)+delta)*.5))*2;
    if(any(lessThan(q,ivec2(0)))||any(greaterThanEqual(q,size)))return vec3(0);
    uvec4 old=texelFetch(priorSectors,q,0);
    if((old.w>>16)==0u||old.x!=texelFetch(receiverId,p,0).r||
       dot(unpackSnorm4x8(old.y).xyz,n)<.94||
       abs(float(old.w>>16)-(65535.+1024.*log2(mv.z)))>6.)return vec3(0);
    vec4 previous=texelFetch(priorBounce,q/2,0);
    float weight=1.-smoothstep(.08,.45,abs(previous.a-nativeScreenLuma(source))/max(.03,previous.a));
    // Only return a bounded fraction of the signed change from the world
    // probe. Adding the full outgoing light would count the first hit twice.
    vec3 ceiling=.27*source+vec3(.003);
    return clamp(previous.rgb,-ceiling,ceiling)*(.45*weight);
}

vec3 nativeDiffuseSource(ivec2 samplePixel,float limit) {
    vec3 color=texelFetch(sceneColor,samplePixel,0).rgb;
    vec3 reflective=texelFetch(specularFallback,samplePixel,0).rgb;
    return nativeBoundRadiance(color-reflective,limit);
}

// The colour attachment predates resolve. Reconstruct local lighting on
// reflected surfaces, but do not import the camera's directional glint.
vec3 nativeReflectedSource(ivec2 p,ivec2 size) {
    vec3 c=texelFetch(sceneColor,p,0).rgb;
    if(screenFrame.lampInfo.x==0u)return c;
    vec4 m=texelFetch(normalAndRoughness,p,0);
    if(abs(m.w)<nativeSunResolveTag)return c;
    float depth=texelFetch(opaqueDepth,p,0).r;
    if(depth<=0.)return c;
    vec3 point=nativeScreenPosition(p,size,depth);
    if(!nativeScreenFinite(point))return c;
    vec3 n=nativeScreenUnit(m.xyz,vec3(0,1,0));
    m.w-=sign(m.w)*(abs(m.w)>=nativeCanopyResolveTag?nativeCanopyResolveTag:nativeSunResolveTag);
    float rough=clamp(m.w>1.5?m.w-2.:abs(m.w),.04,1.);
    uvec4 code=texelFetch(solarMaterial,p,0);
    code.x=0u;
    return c+nativeLightClosure(code,point,n,nativeScreenUnit(screenFrame.eyeAndGiRange.xyz-point,n),rough,false);
}

vec3 nativeSpecularRay(NativeScreenHit hit,ivec2 receiver,ivec2 size,float roughness,float limit,
                       bool wet,out float support) {
    vec3 centre=nativeBoundRadiance(nativeReflectedSource(hit.pixel,size),limit);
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
        color+=w*nativeBoundRadiance(nativeReflectedSource(tap,size),limit);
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
    if(roughness>=nativeScreenGlossCutoff||nativeScreenLuma(response)<.003)return vec3(0);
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
                            vec3 response,vec3 fallback,float limit,int parity) {
    const ivec2 axes[8]=ivec2[8](ivec2(1,0),ivec2(1,1),ivec2(0,1),ivec2(-1,1),
        ivec2(-1,0),ivec2(-1,-1),ivec2(0,-1),ivec2(1,-1));
    const int spans[7]=int[7](1,2,5,11,22,43,79);
    // Resolve the first texel at close contacts. Reserve the extra ring
    // for nearby surfaces and stop once the entire sector is occupied.
    int first=pitch<.065?0:1;
    float range=screenFrame.eyeAndGiRange.w;
    float contactRadius=clamp(.18+pitch*11.,.18,.85);
    vec3 replacement=vec3(0);
    for(int i=parity;i<8;i+=2) {
        float horizon=0.;
        for(int k=first;k<7&&horizon<.995;++k) {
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
            vec4 sourceFrame=texelFetch(normalAndRoughness,q,0);
            vec3 sourceNormal=sourceFrame.xyz;
            if(dot(sourceNormal,sourceNormal)<.2)continue;
            float contact=1.-smoothstep(.25,1.,d/contactRadius);
            float sourceCos=-dot(ray,sourceNormal);
            float facing=smoothstep(.015,.38,sourceCos);
            // Backlit leaf clusters transmit some diffuse radiance and
            // occlude less sky. Do not leak light through opaque walls.
            float openness=abs(sourceFrame.w)>=nativeCanopyResolveTag?
                unpackUnorm4x8(texelFetch(solarMaterial,q,0).z).a:0.;
            facing+=.36*openness*smoothstep(.02,.55,-sourceCos);
            // Reject a grazing silhouette as a bounce source. Only the
            // solid angle actually replaced by this hit may remove sky.
            float thickness=smoothstep(.33,1.35,d/max(pitch,.0001));
            float facingPair=smoothstep(.08,.65,-dot(n,sourceNormal));
            float accepted=(sector-horizon)*(1.-.48*openness)*mix(.54+.26*facingPair,.90,contact)*thickness;
            // The source already includes its own direct and indirect light.
            // Specular highlights must not become diffuse emitters.
            vec3 incoming=nativeDiffuseSource(q,limit);
            if(screenFrame.reflectionRange.w>.5&&accepted>.015&&d<6.0)
                incoming=max(vec3(0),incoming+nativeReturnRadiance(q,size,sourceNormal,incoming));
            if(screenFrame.lampInfo.x>0u&&abs(sourceFrame.w)>=nativeSunResolveTag)
                incoming+=nativeLightClosure(texelFetch(solarMaterial,q,0),p+delta,sourceNormal,
                    nativeScreenUnit(screenFrame.eyeAndGiRange.xyz-p-delta,sourceNormal),1.,true);
            // Bound the additional returns between facing diffuse patches
            // by their two albedos and projected exchange factor.
            vec3 reflectance=texelFetch(diffuseResponse,q,0).rgb;
            float coupling=.42*sector*facing*facingPair;
            vec3 returns=clamp(response*reflectance*coupling*coupling,vec3(0),vec3(.16));
            incoming*=facing/(1.-returns);
            replacement+=accepted*(response*incoming-fallback*mix(facing,1.,contact));
            horizon=mix(horizon,sector,1.-.48*openness);
        }
    }
    return replacement*.125;
}

// Cache only the newly integrated half of the horizon. Nothing read from
// history is written back. A moving blocker can therefore survive at most
// one frame. Primary visibility, reflections and contact rays remain current.
vec3 deferredDiffuse(ivec2 px,ivec2 size,vec3 point,vec3 normal,float pitch,float depth,
                     vec3 response,vec3 fallback,float limit,out uvec4 record) {
    int parity=int(screenFrame.reflectionRange.z)>1?1:0;
    vec3 fresh=nativeHorizonTransport(px,size,point,normal,pitch,response,fallback,limit,parity);
    record=uvec4(0);
    if(screenFrame.reflectionRange.z>0.) {
        uint id=texelFetch(receiverId,px,0).r;
        float signal=nativeScreenLuma(fallback)+.25*nativeScreenLuma(response);
        vec3 bounded=clamp(fresh,vec3(-65000.),vec3(65000.));
        // Normal in 3x8 bits, logarithmic depth in 16 bits at ~0.1% resolution.
        // Retain the full ID. Signed transport includes the lost sky at a contact.
        uint facing=packSnorm4x8(vec4(normal,0.));
        uint z=uint(clamp(round(65535.+1024.*log2(depth)),1.,65535.));
        uint level=uint(clamp(round(160.+12.*log2(max(signal,1.e-6))),0.,255.));
        record=uvec4(id,facing|(level<<24),packHalf2x16(bounded.rg),
                     (packHalf2x16(vec2(bounded.b,0.))&65535u)|(z<<16));
        if(screenFrame.reflectionRange.w>.5) {
            vec4 mv=texelFetch(receiverMotion,px,0);
            vec2 delta=mv.xy*vec2(size);
            ivec2 q=px+ivec2(round(delta));
            if(mv.w>0.&&mv.z>0.&&dot(delta,delta)<144.&&
               all(greaterThanEqual(q,ivec2(0)))&&all(lessThan(q,size))) {
                uvec4 old=texelFetch(priorSectors,q,0);
                float expected=65535.+1024.*log2(mv.z);
                if(old.x==id&&(old.w>>16)!=0u&&abs(float(old.w>>16)-expected)<3.0&&
                   abs(int(old.y>>24)-int(level))<=2&&dot(unpackSnorm4x8(old.y).xyz,normal)>.974) {
                    return fresh+vec3(unpackHalf2x16(old.z),unpackHalf2x16(old.w&65535u).x);
                }
            }
        }
    }
    return fresh+nativeHorizonTransport(px,size,point,normal,pitch,response,fallback,limit,1-parity);
}

// A visibility-weighted spatial interpolation. Discard probes behind
// the receiver plane to keep the outside of a wall separate from its inside.
vec4 nativeWorldGather(vec3 point,vec3 n) {
    vec3 at=(point-screenFrame.worldOriginCount.xyz)/probePitch-.5;
    vec3 edge=min(at,vec3(lattice-1)-at);
    float fade=smoothstep(.0,2.,min(edge.x,min(edge.y,edge.z)));
    if(fade<=0.)return vec4(0);
    vec3 loc=at+.46*n;
    ivec3 lo=ivec3(floor(loc));
    vec3 f=fract(loc);
    vec4 sum=vec4(0.);
    float weight=0.;
    for(int i=0;i<8;i++) {
        ivec3 offset=ivec3(i&1,(i>>1)&1,i>>2);
        ivec3 cell=lo+offset;
        if(any(lessThan(cell,ivec3(0)))||any(greaterThanEqual(cell,lattice)))continue;
        vec3 w=mix(1.-f,f,vec3(offset));
        float k=w.x*w.y*w.z*smoothstep(-.06,.23,dot(vec3(cell)-at,n));
        if(k<.0001)continue;
        for(int a=0;a<3;a++){
            if(abs(n[a])<.03)continue;
            ivec3 addr=cell;
            addr.z+=(a*2+(n[a]<0.?1:0))*lattice.z;
            sum+=k*n[a]*n[a]*texelFetch(worldTransport,addr,0);
        }
        weight+=k;
    }
    return sum*(fade/max(.05,weight));
}

void main() {
    ivec2 pixel=ivec2(gl_GlobalInvocationID.xy);
    ivec2 size=imageSize(screenedColor);
    if(any(greaterThanEqual(pixel,size)))return;
    vec4 color=texelFetch(sceneColor,pixel,0);
    uint layer=uint(screenFrame.reflectionRange.y);
    uvec4 record=uvec4(0);
    vec3 isolated=vec3(0);
    vec4 bounce=vec4(0);
    vec4 frame=texelFetch(normalAndRoughness,pixel,0);
    float depth=texelFetch(opaqueDepth,pixel,0).r;
    if(depth>0.0&&dot(frame.xyz,frame.xyz)>=.20&&nativeScreenFinite(color.rgb)) {
        vec3 normal=nativeScreenUnit(frame.xyz,vec3(0,1,0));
        bool deferred=abs(frame.w)>=nativeSunResolveTag;
        if(deferred)frame.w-=sign(frame.w)*(abs(frame.w)>=nativeCanopyResolveTag?
            nativeCanopyResolveTag:nativeSunResolveTag);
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
            float pore=0.;
            if(deferred) {
                uvec4 closure=texelFetch(solarMaterial,pixel,0);
                pore=unpackUnorm4x8(closure.z).a;
                color.rgb+=nativeLightClosure(closure,point,normal,view,roughness,false);
            }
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
                    // Screen contact occlusion should not black out a porous crown.
                    weight*=1.-.58*pore;
                    vec3 lit=max(vec3(0),color.rgb-cachedDiffuse.rgb-cachedSpecular.rgb);
                    vec3 solar=diffuse.rgb*screenFrame.incident.rgb*(cosine/3.14159265);
                    color.rgb-=min(lit,max(vec3(0.),solar))*(.68*weight);
                }
            }
            if(layer!=3u&&diffuseTrace>0.&&nativeScreenLuma(diffuse.rgb)>.003)
                indirect+=diffuseTrace*deferredDiffuse(pixel,size,point,normal,worldPixel,depth,
                    diffuse.rgb,cachedDiffuse.rgb,min(48.,limit),record);
            if(layer!=2u)reflection=nativeSpecularCorrection(pixel,size,point,normal,view,roughness,bias,specularResponse,cachedSpecular.rgb,limit,wet);
            // Replace the corresponding probe contribution only for rays with
            // trustworthy screen geometry. Direct light, emissive and the
            // atmospheric source stay in the original HDR radiance.
            if((record.w>>16)!=0u&&all(equal(pixel&1,ivec2(0))))
                bounce=vec4(clamp(indirect,vec3(-48.),vec3(48.)),nativeScreenLuma(nativeDiffuseSource(pixel,min(48.,limit))));
            if(screenFrame.worldOriginCount.w>0.&&layer!=3u&&diffuseTrace>0.) {
                vec4 field=nativeWorldGather(point,normal);
                // Replace a bounded share of the ambient estimate. Do not
                // inject it back into the temporal return or darken emissives.
                vec3 ambient=max(vec3(0),cachedDiffuse.rgb+indirect);
                vec3 blocked=min(ambient,diffuse.rgb*screenFrame.localSky.rgb);
                indirect+=diffuseTrace*(1.-.40*pore)*(diffuse.rgb*field.rgb-blocked*field.a);
            }
            color.rgb=max(vec3(0),color.rgb+indirect+reflection);
            if(layer==2u)isolated=max(vec3(0),cachedDiffuse.rgb+indirect);
            if(layer==3u)isolated=max(vec3(0),cachedSpecular.rgb+reflection);
        }
    }
    if(screenFrame.reflectionRange.z>0.) {
        imageStore(nextSectors,pixel,record);
        if(all(equal(pixel&1,ivec2(0))))imageStore(nextBounce,pixel/2,bounce);
    }
    imageStore(screenedColor,pixel,layer==0u?color:vec4(isolated,color.a));
}

#endif
