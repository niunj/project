#ifndef NATIVE_VOXEL_OCEAN_GLSL
#define NATIVE_VOXEL_OCEAN_GLSL

#include "native_voxel_ocean_types.glsl"
#include "native_voxel.glsl"
#include "native_voxel_atmosphere.glsl"
#include "native_voxel_cloud_lighting.glsl"
#include "native_voxel_reflected_sky.glsl"
#include "marine_water_radiance.glsl"
#include "rain_water.glsl"
#ifdef NATIVE_OCEAN_SOLID_REFLECTION
#define NATIVE_QUERY_SET 3
#define NATIVE_QUERY_VIEW_BINDING 1
#define NATIVE_QUERY_DIRECTORY_BINDING 2
#define NATIVE_QUERY_CELLS_BINDING 3
#include "native_voxel_query.glsl"
#include "native_voxel_solid_lighting.glsl"
#endif

layout(set=2,binding=0) uniform sampler2D sceneColor;
layout(set=2,binding=1) uniform sampler2D sceneDepth;
layout(set=2,binding=2) uniform sampler2D reflectedEnvironment;
layout(set=2,binding=3) uniform sampler2D wakeFoamField;

#include "native_voxel_ocean_screen.glsl"
#include "native_voxel_shadow_pages.glsl"

struct NativeOceanHit {
    vec3 position;
    vec3 normal;
    float distance;
    float coverage;
    float slopeVariance;
    vec2 filteredSlope;
    float crest;
    float footprint;
    vec4 projectedFootprint;
    float depositedFoam;
    vec3 foamHistory;
    float crestCompression;
    bool underwater;
};

#include "native_voxel_water_optics.glsl"

float nativeOceanWaveFootprint(vec4 footprint,vec2 heading) {
    return footprint.w>0.0?length(vec2(footprint.z,footprint.w*dot(footprint.xy,heading))):footprint.z;
}

struct NativeOceanField {
    float height;
    vec2 slope;
    float slopeVariance;
    vec2 filteredSlope;
    float crest;
    float depositedFoam;
    vec3 foamHistory;
    vec3 horizontalStrain;
};

float nativeOceanChartEdge(vec2 uv) {
    return min(min(uv.x,uv.y),min(1.0-uv.x,1.0-uv.y));
}

vec4 nativeOceanWakeSample(uint tile,vec2 uv) {
    vec2 size=vec2(textureSize(wakeFoamField,0));
    vec2 texel=vec2(1.0)/vec2(size.x*.5,size.y);
    uv=clamp(uv,.5*texel,1.0-.5*texel);
    return textureLod(wakeFoamField,vec2(.5*(float(tile)+uv.x),uv.y),0.0);
}

vec4 nativeOceanDisturbanceAt(vec2 chart,float footprint) {
    if(voxelFrame.oceanDisturbance.counts.z==0u)return vec4(0);
    vec2 outer=(chart-NATIVE_OCEAN_FRAME.wakeFar.xy)*NATIVE_OCEAN_FRAME.wakeFar.z;
    float edge=nativeOceanChartEdge(outer);
    if(edge<=0.0)return vec4(0);
    vec2 close=(chart-NATIVE_OCEAN_FRAME.wakeNear.xy)*NATIVE_OCEAN_FRAME.wakeNear.z;
    float nearWeight=smoothstep(.012,.085,nativeOceanChartEdge(close))*(1.0-smoothstep(.90,3.8,footprint));
    vec4 result=vec4(0);
    if(nearWeight<.998)result=nativeOceanWakeSample(1u,outer)*(1.0-nearWeight);
    if(nearWeight>.002)result+=nativeOceanWakeSample(0u,close)*nearWeight;
    result*=smoothstep(0.0,.045,edge);
    result.xyz*=1.0-smoothstep(1.0,8.0,footprint);
    return result;
}

#ifdef NATIVE_SEA_COMPUTE
// Sample the spectrum at the common eye once per compute group.
shared uint submergedEye;
// Resolve the representative ray once. After the compute barrier the
// owning full-rate invocation replaces its own solution with radiance.
layout(set=2,binding=5,rgba32f) uniform image2D waterResult;
layout(set=2,binding=10) uniform sampler2D oceanSpectrum;
// Never filter across plane borders or apply an isotropic cache to an
// unresolved anisotropic band. Unsorted user spectra use a shorter prefix.
int cachedWaves(vec2 chart,float width,int count,out vec2 uv,out vec4 wave) {
    wave=vec4(0.);
    uv=vec2(0.);
    if(count==0)return 0;
    for(int level=0;level<2;level++){
        float pitch=level==0?.3125:1.25;
        vec2 p=chart/pitch-floor(voxelFrame.eye.xz/pitch)+128.;
        int n=int(NATIVE_OCEAN_FRAME.phases[5+level].z);
        if(n<1||n>count||NATIVE_OCEAN_FRAME.phases[7+level].z*width>.55||
           any(lessThan(p,vec2(0)))||any(greaterThan(p,vec2(255))))continue;
        uv=(p+vec2(level*256,0)+.5)/vec2(512,768);
        wave=textureLod(oceanSpectrum,uv,0.);
        return n;
    }
    return 0;
}
#endif

NativeOceanField nativeOceanField(vec2 chart,float footprint,vec4 projectedFootprint,bool evaluateBreaking,
                                  float opticalSpread) {
    NativeOceanField result=NativeOceanField(0.0,vec2(0),0.0,vec2(0),0.0,0.0,vec3(0),vec3(0));
    int n=int(min(NATIVE_OCEAN_FRAME.spectral.x,uint(nativeOceanWaveCount)));
    // The transverse footprint bounds every directional footprint from
    // below, independent of wave order. Wake foam still contributes.
    if(n>0&&NATIVE_OCEAN_FRAME.phases[3].w*projectedFootprint.z>=2.601) {
        result.slopeVariance=NATIVE_OCEAN_FRAME.phases[7].w;
        n=0;
    }
    int start=0;
#ifdef NATIVE_SEA_COMPUTE
    if(opticalSpread==0.) {
        vec2 uv;vec4 band;
        start=cachedWaves(chart,length(projectedFootprint.zw),n,uv,band);
        result.height=band.x;
        result.slope=band.yz;
        result.crest=band.w;
        if(start>0&&evaluateBreaking) {
            result.foamHistory=textureLod(oceanSpectrum,uv+vec2(0,1./3.),0.).xyz;
            result.horizontalStrain=textureLod(oceanSpectrum,uv+vec2(0,2./3.),0.).xyz;
        }
    }
#endif
    for(int i=start;i<n;++i) {
        vec4 wave=NATIVE_OCEAN_FRAME.spectrum[i];
        float wavelengthInPixel=wave.y*nativeOceanWaveFootprint(projectedFootprint,wave.zw);
        float resolution=1.0-smoothstep(.55,2.6,wavelengthInPixel);
        float slope=wave.x*wave.y;
        result.slopeVariance+=.5*slope*slope*(1.0-resolution*resolution);
        if(resolution<=0.0)continue;
        float phase=wave.y*dot(wave.zw,chart)+NATIVE_OCEAN_FRAME.phases[i].x;
        float sine=sin(phase),cosine=cos(phase);
        float crest=wave.x*cosine*resolution;
        result.height+=crest;
        vec2 gradient=-slope*resolution*sine*wave.zw;
        result.slope+=gradient;
        if(opticalSpread>0.0) {
            // At wide footprints, transfer some of the repeating wind-sea
            // slopes to statistical roughness. Keep the long swell resolved.
            float blur=opticalSpread*smoothstep(.042,.28,wave.y);
            result.filteredSlope+=blur*gradient;
            result.slopeVariance+=.5*slope*slope*resolution*resolution*blur*(2.0-blur);
        }
        result.crest+=crest*wave.y*wave.y;
        if(evaluateBreaking) {
            float curvature=wave.x*resolution*wave.y*wave.y;
            vec4 age=NATIVE_OCEAN_FRAME.foamPhaseRotation[i];
            result.foamHistory.xy+=curvature*(cosine*age.xz-sine*age.yw);
            result.foamHistory.z+=.5*curvature*curvature;
            result.horizontalStrain+=crest*wave.y*vec3(wave.z*wave.z,wave.w*wave.w,wave.z*wave.w);
        }
    }
    vec4 disturbance=nativeOceanDisturbanceAt(chart,footprint);
    result.height+=disturbance.x;
    result.slope+=disturbance.yz;
    result.depositedFoam=disturbance.w;
    return result;
}

NativeOceanField nativeOceanField(vec2 chart,float footprint,bool evaluateBreaking) {
    return nativeOceanField(chart,footprint,vec4(0.0,0.0,footprint,0.0),evaluateBreaking,0.0);
}

float nativeOceanWaveExtent() {
    return NATIVE_OCEAN_FRAME.phases[2].w;
}

bool nativeOceanEvaluateEye(float extent) {
    vec3 eye=voxelFrame.eye.xyz;
    if(NATIVE_OCEAN_FRAME.spectral.y==0u||max(abs(eye.x),abs(eye.z))>NATIVE_OCEAN_FRAME.region.y||eye.y<=NATIVE_OCEAN_FRAME.region.z)return false;
    float relativeHeight=eye.y-nativeOceanDatum(eye.xz).x;
    if(relativeHeight>=extent)return false;
    if(relativeHeight<-extent)return true;
    return relativeHeight<nativeOceanField(eye.xz,0.0,false).height;
}

bool nativeOceanCameraSubmerged(float extent) {
#ifdef NATIVE_SEA_COMPUTE
    return submergedEye!=0u;
#else
    return nativeOceanEvaluateEye(extent);
#endif
}

bool nativeOceanCameraSubmerged() {
    return nativeOceanCameraSubmerged(nativeOceanWaveExtent());
}

bool nativeOceanSlab(float origin,float direction,float halfExtent,inout vec2 range) {
    if(abs(direction)<1.e-8)return abs(origin)<=halfExtent;
    vec2 crossing=(vec2(-halfExtent,halfExtent)-origin)/direction;
    range=max(range,vec2(min(crossing.x,crossing.y),-max(crossing.x,crossing.y)));
    return range.x<=-range.y;
}

float nativeOceanMeanRoot(vec3 coefficients,vec2 range) {
    float a=coefficients.x,b=coefficients.y,c=coefficients.z;
    if(abs(a)<1.e-13) {
        if(abs(b)<1.e-8)return -1.0;
        float root=-c/b;
        return root>=range.x&&root<=range.y?root:-1.0;
    }
    float discriminant=b*b-4.0*a*c;
    if(discriminant<0.0)return -1.0;
    float q=-.5*(b+(b<0.0?-1.0:1.0)*sqrt(discriminant));
    float u=q/a,v=abs(q)>1.e-15?c/q:u;
    float first=min(u,v),next=max(u,v);
    if(first>=range.x&&first<=range.y)return first;
    return next>=range.x&&next<=range.y?next:-1.0;
}

// The Newton footprint is fixed for all iterations of one ray. Fully
// filtered harmonics have exactly zero height and gradient. Retain them
// for final anisotropic shading, where their slope variance still matters.
int nativeResolvedHarmonics(float footprint) {
    int n=int(min(NATIVE_OCEAN_FRAME.spectral.x,uint(nativeOceanWaveCount)));
    for(int group=0;group<4&&4*group<n;++group)
        if(NATIVE_OCEAN_FRAME.phases[3+group].w*footprint>=2.601)return group*4;
    return n;
}

float nativeOceanResidual(int count,vec3 eye,vec3 ray,vec3 coefficients,
                          float distance,float footprint,float displacement,out float derivative) {
    vec2 ground=eye.xz+ray.xz*distance;
    // Isotropic Newton samples need only displacement and its gradient.
    // Keep the anisotropic slope variance and foam evaluation at the final hit.
    float height=0.0;
    vec2 gradient=vec2(0);
    int start=0;
#ifdef NATIVE_SEA_COMPUTE
    vec2 uv;vec4 band;
    start=cachedWaves(ground,footprint,count,uv,band);
    height=band.x;
    gradient=band.yz;
#endif
    for(int i=start;i<count;++i) {
        vec4 wave=NATIVE_OCEAN_FRAME.spectrum[i];
        float resolution=1.0-smoothstep(.55,2.6,wave.y*footprint);
        if(resolution<=0.0)continue;
        float phase=wave.y*dot(wave.zw,ground)+NATIVE_OCEAN_FRAME.phases[i].x;
        height+=wave.x*cos(phase)*resolution;
        gradient+=(-wave.x*wave.y*resolution*sin(phase))*wave.zw;
    }
    vec3 wake=footprint>=8.0?vec3(0):nativeOceanDisturbanceAt(ground,footprint).xyz;
    derivative=2.0*coefficients.x*distance+coefficients.y-displacement*dot(gradient+wake.yz,ray.xz);
    // The offset quadratic keeps the metre-scale water height independent of
    // subtracting two Earth-radius floating-point distances.
    return (coefficients.x*distance+coefficients.y)*distance+coefficients.z-displacement*(height+wake.x);
}

// Bracket tests consume only the sign. Outside the conservative wave
// envelope the signed distance to the quadratic datum proves this without
// evaluating any harmonics. In the uncertain band evaluate the full field.
float nativeOceanBracketSide(int count,vec3 eye,vec3 ray,vec3 coefficients,
                             float t,float footprint,float displacement,float envelope) {
    float datum=(coefficients.x*t+coefficients.y)*t+coefficients.z;
    float guard=.002+2.e-6*(abs(coefficients.x*t*t)+abs(coefficients.y*t)+abs(coefficients.z));
    if(abs(datum)>envelope*displacement+guard)return datum;
    // Sign-only queries do not need gradients. Bound the unvisited tail
    // before each band, preserving the original order for unsorted spectra.
    vec2 ground=eye.xz+ray.xz*t;
    float height=0.;
    int start=0;
#ifdef NATIVE_SEA_COMPUTE
    vec2 uv;vec4 band;
    start=cachedWaves(ground,footprint,count,uv,band);
    height=band.x;
#endif
    for(int i=start;i<count;++i) {
        if((i&3)==0&&i!=0) {
            float residual=datum-displacement*height;
            if(abs(residual)>displacement*NATIVE_OCEAN_FRAME.phases[8+i/4].w+guard)return residual;
        }
        vec4 wave=NATIVE_OCEAN_FRAME.spectrum[i];
        float resolution=1.-smoothstep(.55,2.6,wave.y*footprint);
        if(resolution>0.)height+=wave.x*cos(wave.y*dot(wave.zw,ground)+NATIVE_OCEAN_FRAME.phases[i].x)*resolution;
    }
    if(footprint<8.)height+=nativeOceanDisturbanceAt(ground,footprint).x;
    return datum-displacement*height;
}

bool nativeOceanSolve(vec3 unitRay,float rayFootprint,float opaqueDistance,out vec3 solution) {
    if(NATIVE_OCEAN_FRAME.spectral.y==0u||NATIVE_OCEAN_FRAME.region.y<=0.0)return false;
    vec3 eye=voxelFrame.eye.xyz;
    float halfExtent=max(NATIVE_OCEAN_FRAME.region.y,NATIVE_OCEAN_FRAME.foamPattern.w);
    vec2 packedRange=vec2(.001,-2.e7);
    if(!nativeOceanSlab(eye.x,unitRay.x,halfExtent,packedRange)||
       !nativeOceanSlab(eye.z,unitRay.z,halfExtent,packedRange))return false;
    vec2 range=vec2(packedRange.x,-packedRange.y);
    vec2 start=nativeOceanPrincipalAxes(eye.xz),direction=nativeOceanPrincipalAxes(unitRay.xz);
    vec2 curvature=max(NATIVE_OCEAN_FRAME.curvature.xy,vec2(0));
    vec2 datumSlope=NATIVE_OCEAN_FRAME.phases[0].zw;
    vec3 coefficients=vec3(.5*dot(curvature*direction,direction),
        unitRay.y-dot(datumSlope,unitRay.xz)+dot(curvature*start,direction),
        eye.y-NATIVE_OCEAN_FRAME.region.x-dot(datumSlope,eye.xz)+.5*dot(curvature*start,start));
    float amplitude=nativeOceanWaveExtent();
    if(opaqueDistance>0.0&&opaqueDistance<range.y) {
        if(opaqueDistance<=range.x)return false;
        // The datum is a convex quadratic. Even the highest possible crest
        // is behind this opaque pixel when its minimum stays above the wave envelope.
        float closest=coefficients.x>1.e-13?
            clamp(-coefficients.y/(2.0*coefficients.x),range.x,opaqueDistance):
            (coefficients.y<0.0?opaqueDistance:range.x);
        float height=(coefficients.x*closest+coefficients.y)*closest+coefficients.z;
        if(height>amplitude+.01)return false;
    }
    float distance=nativeOceanMeanRoot(coefficients,range);
    bool meanHit=distance>=0.0;
    if(!meanHit) {
        // A crest or trough can meet the near eye even when the mean datum
        // lies behind it. Seed at the nearest reachable envelope in this case.
        float upper=nativeOceanMeanRoot(coefficients-vec3(0,0,amplitude),range);
        float lower=nativeOceanMeanRoot(coefficients+vec3(0,0,amplitude),range);
        distance=upper<0.0?lower:(lower<0.0?upper:min(upper,lower));
        if(distance<0.0||amplitude<=0.0)return false;
    }
    vec3 datum=nativeOceanDatum(eye.xz+unitRay.xz*distance);
    vec3 datumNormal=nativeUnit(vec3(-datum.y,1,-datum.z),vec3(0,1,0));
    float incidence=abs(dot(datumNormal,unitRay));
    float footprint=max(1.e-6,rayFootprint)*distance/max(incidence,.08);
    // Keep resolved swell in the silhouette of a rough sea at deck height.
    // The wavelength filter already excludes short waves from distant hits.
    float roughSea=smoothstep(.65,3.8,amplitude);
    float displacement=max(smoothstep(.035,.16,incidence),
        1.0-smoothstep(12.0,mix(80.0,230.0,roughSea),distance));

    // For mean-only rays there can be no nearer displaced sample. For
    // displaced rays keep the complete Newton/bisection bracket.
    bool resolved=meanHit;
    if(amplitude>0.0&&displacement>0.0) {
        float slope=abs(2.0*coefficients.x*distance+coefficients.y);
        float halfSpan=2.0*amplitude*displacement/max(.04,slope);
        vec2 bracket=clamp(vec2(distance-halfSpan,distance+halfSpan),vec2(range.x),vec2(range.y));
        if(opaqueDistance>0.0&&min(bracket.x,distance)>=opaqueDistance)return false;
        int count=nativeResolvedHarmonics(footprint);
        float derivative;
        float t=distance;
        float lastT=-1.,lastResidual=0.;
        bool refined=false;
        for(int i=0;i<3;++i) {
            float residual=nativeOceanResidual(count,eye,unitRay,coefficients,t,footprint,displacement,derivative);
            lastT=t;
            lastResidual=residual;
            if(abs(residual)<.002) {
                distance=t;
                refined=true;
                break;
            }
            if(abs(derivative)<1.e-6)break;
            float next=t-residual/derivative;
            if(next<bracket.x||next>bracket.y)break;
            t=next;
        }
        // Slow path for steep crests and rays that start inside the
        // displacement envelope. Keep the bounded datum fallback at range.
        // A converged Newton iterate within the bracket is accepted by
        // the fallback unless the grazing search finds an earlier crossing.
        if(!refined||incidence<.15) {
            float startResidual=nativeOceanBracketSide(count,eye,unitRay,coefficients,bracket.x,footprint,displacement,amplitude);
            float endResidual=nativeOceanBracketSide(count,eye,unitRay,coefficients,bracket.y,footprint,displacement,amplitude);
            bool crossing=(startResidual>0.0)!=(endResidual>0.0);
            if(!crossing&&incidence<.15) {
                float intervalStart=bracket.x;
                for(int i=1;i<=4;++i) {
                    float intervalEnd=mix(bracket.x,bracket.y,float(i)*.25);
                    float residual=i==4?endResidual:
                        nativeOceanBracketSide(count,eye,unitRay,coefficients,intervalEnd,footprint,displacement,amplitude);
                    if((startResidual>0.0)!=(residual>0.0)) {
                        bracket=vec2(intervalStart,intervalEnd);
                        crossing=true;
                        break;
                    }
                    intervalStart=intervalEnd;
                    startResidual=residual;
                }
            }
            if(crossing&&(!refined||t<bracket.x||t>bracket.y)) {
                t=clamp(t,bracket.x,bracket.y);
                for(int i=0;i<5;++i) {
                    // The bracket tests never touch the last Newton derivative.
                    float residual=lastResidual;
                    if(i!=0||t!=lastT)
                        residual=nativeOceanResidual(count,eye,unitRay,coefficients,t,footprint,displacement,derivative);
                    if(abs(residual)<.002)break;
                    if((residual>0.0)==(startResidual>0.0))bracket.x=t;
                    else bracket.y=t;
                    float next=abs(derivative)>1.e-6 ? t-residual/derivative : .5*(bracket.x+bracket.y);
                    t=next>bracket.x&&next<bracket.y?next:.5*(bracket.x+bracket.y);
                }
                distance=t;
                refined=true;
            }
        }
        resolved=resolved||refined;
    }
    // Skip normal/foam reconstruction behind terrain, decks and opaque
    // objects. The caller still applies the submerged path to that pixel.
    if(!resolved||(opaqueDistance>=0.0&&distance>=opaqueDistance))return false;

    solution=vec3(distance,footprint,incidence);
    return true;
}

bool nativeOceanIntersect(ivec2 pixel,vec3 unitRay,float rayFootprint,float opaqueDistance,out NativeOceanHit hit) {
    vec3 solution;
#ifdef NATIVE_REFLECTION_PASS
    bool solved=nativeOceanSolve(unitRay,rayFootprint,opaqueDistance,solution);
    imageStore(waterResult,pixel,solved?vec4(solution,1):vec4(-1,0,0,0));
    if(!solved||submergedEye!=0u||solution.x<24.||solution.x>=2400.)return false;
#elif defined(NATIVE_SEA_COMPUTE)
    ivec2 witness=min((pixel/2)*2+1,imageSize(waterResult)-1);
    if(all(equal(pixel,witness))) {
        solution=imageLoad(waterResult,pixel).xyz;
        if(solution.x<0.)return false;
    } else if(!nativeOceanSolve(unitRay,rayFootprint,opaqueDistance,solution))return false;
#else
    if(!nativeOceanSolve(unitRay,rayFootprint,opaqueDistance,solution))return false;
#endif
    float distance=solution.x,footprint=solution.y,incidence=solution.z;
    vec3 eye=voxelFrame.eye.xyz;
    float halfExtent=max(NATIVE_OCEAN_FRAME.region.y,NATIVE_OCEAN_FRAME.foamPattern.w);
    vec2 curvature=max(NATIVE_OCEAN_FRAME.curvature.xy,vec2(0));
    float amplitude=nativeOceanWaveExtent();
    hit.position=eye+unitRay*distance;
    float chartRadius=max(abs(hit.position.x),abs(hit.position.z));
    if(chartRadius<=NATIVE_OCEAN_FRAME.region.y&&hit.position.y<=NATIVE_OCEAN_FRAME.region.z)return false;
    vec3 datum=nativeOceanDatum(hit.position.xz);
    hit.underwater=nativeOceanCameraSubmerged(amplitude);
    vec3 localUp=nativeUnit(vec3(-datum.y,1,-datum.z),vec3(0,1,0));
    float tangentIncidence=clamp(abs(dot(localUp,unitRay)),.012,1.0);
    vec2 longitudinal=unitRay.xz/max(length(unitRay.xz),1.e-7);
    float transverse=max(1.e-6,rayFootprint)*distance;
    // The pixel's projection is long along the glancing ray and narrow
    // across it. Resolve slopes against the wave's own direction. Keep
    // the physical intersection filtering independent of the shading.
    hit.projectedFootprint=vec4(longitudinal,transverse,
        transverse*sqrt(max(0.0,1.0/(tangentIncidence*tangentIncidence)-1.0)));
    float wind=max(NATIVE_OCEAN_FRAME.wind.z,length(voxelFrame.precipitationWind.xy));
    bool evaluateBreaking=!hit.underwater&&wind>4.3&&footprint<5.0;
    float opticalSpread=hit.underwater?0.0:
        .82*smoothstep(.085,.66,max(transverse,.38*hit.projectedFootprint.w))*smoothstep(2.0,8.0,wind);
    NativeOceanField field=nativeOceanField(hit.position.xz,footprint,hit.projectedFootprint,evaluateBreaking,opticalSpread);
    vec2 slope=datum.yz+field.slope;
    hit.normal=nativeUnit(vec3(-slope.x,1,-slope.y),vec3(0,1,0));
    hit.distance=distance;
    float edge=halfExtent-chartRadius;
    float feather=NATIVE_OCEAN_FRAME.region.w;
    if(max(curvature.x,curvature.y)>1.e-9) {
        // Feather the finite chart into aerial perspective where its far
        // boundary is visible, including grazing views from deck height.
        float observerHeight=eye.y-nativeOceanDatum(eye.xz).x;
        feather=max(feather,.34*halfExtent*smoothstep(140.0,1100.0,observerHeight));
        float distant=smoothstep(.40,.78,distance/halfExtent);
        float grazing=1.0-smoothstep(.012,.055,incidence);
        feather=max(feather,.18*halfExtent*distant*grazing);
    }
    hit.coverage=smoothstep(0.0,max(.01,feather),edge)*NATIVE_OCEAN_FRAME.phases[1].w;
    hit.footprint=footprint;
    hit.slopeVariance=field.slopeVariance;
    hit.filteredSlope=field.filteredSlope;
    hit.crest=field.crest;
    hit.depositedFoam=field.depositedFoam;
    hit.foamHistory=field.foamHistory;
    // Horizontal orbital compression derived from the same waves as the
    // waterline. This Jacobian is a breaking cue for the foam material.
    vec3 strain=field.horizontalStrain*mix(.70,1.45,smoothstep(6.0,19.0,wind));
    hit.crestCompression=1.0-((1.0-strain.x)*(1.0-strain.y)-strain.z*strain.z);
    return hit.coverage>0.0;
}

float nativeOceanFresnel(float incidentCosine,float fromIor,float toIor) {
    float ni=clamp(incidentCosine,0.0,1.0),ratio=fromIor/toIor;
    float sineSquared=ratio*ratio*(1.0-ni*ni);
    if(sineSquared>=1.0)return 1.0;
    float transmitted=sqrt(max(0.0,1.0-sineSquared));
    float rs=(fromIor*ni-toIor*transmitted)/max(fromIor*ni+toIor*transmitted,1.e-6);
    float rp=(toIor*ni-fromIor*transmitted)/max(toIor*ni+fromIor*transmitted,1.e-6);
    return .5*(rs*rs+rp*rp);
}

vec3 nativeOceanSurfaceWind() {
    vec3 authored=NATIVE_OCEAN_FRAME.wind.xyz;
    vec2 weather=voxelFrame.precipitationWind.xy;
    float speed=length(weather);
    float weight=smoothstep(0.0,4.0,speed-authored.z);
    // The authored sea spectrum can retain a rough surface after the local
    // weather calms. Stronger local wind drives the optical short waves.
    vec2 direction=mix(authored.xy,weather/max(speed,.001),weight);
    float magnitude=length(direction);
    return vec3(magnitude>.005?direction/magnitude:authored.xy,max(authored.z,speed));
}

vec3 nativeOceanGlint(vec3 normal,vec3 light,vec3 view,vec3 radiance,vec3 surfaceWind,
                      float roughness,float ior,float angularRadius) {
    if(all(equal(radiance,vec3(0))))return vec3(0);
    float nl=dot(normal,light),nv=dot(normal,view);
    if(nl<=0.0||nv<=0.0)return vec3(0);
    vec3 h=nativeUnit(view+light,normal);
    float nh=clamp(dot(normal,h),0.0,1.0),vh=clamp(dot(view,h),0.0,1.0);
    vec3 wind=vec3(surfaceWind.x,0,surfaceWind.y);
    vec3 tangent=nativeUnit(wind-normal*dot(wind,normal),vec3(1,0,0));
    vec3 bitangent=cross(normal,tangent);
    // Wind-aligned capillary slopes broaden the reflected lobe along the
    // wind. The product of both widths preserves the isotropic lobe area.
    float stretch=mix(1.0,1.30,smoothstep(1.5,15.0,surfaceWind.z));
    vec2 alpha=roughness*roughness*vec2(stretch,1.0/stretch);
    // The light has a finite disc. Its angular width contributes to the
    // distribution of half vectors even when the water is almost flat.
    alpha=sqrt(alpha*alpha+.25*angularRadius*angularRadius);
    vec2 hT=vec2(dot(h,tangent),dot(h,bitangent))/alpha;
    float term=dot(hT,hT)+nh*nh;
    float distribution=1.0/max(nativeOceanPi*alpha.x*alpha.y*term*term,1.e-9);
    vec2 vT=alpha*vec2(dot(view,tangent),dot(view,bitangent));
    vec2 lT=alpha*vec2(dot(light,tangent),dot(light,bitangent));
    float smith=.5/max(nl*sqrt(nv*nv+dot(vT,vT))+nv*sqrt(nl*nl+dot(lT,lT)),1.e-5);
    return radiance*(nl*nativeOceanFresnel(vh,1.0,ior)*distribution*smith);
}

vec3 nativeOceanSkySample(vec3 point,vec3 direction) {
    if(NATIVE_OCEAN_FRAME.spectral.z==0u)return nativeSkyRadianceAt(point,direction,false);
    return nativeSkyAtlasRay(reflectedEnvironment,point,direction);
}

float nativeOceanMeanFresnel(float cosine,float ior,float viewSlopeRms) {
    // Three-point Gaussian quadrature of the projected facet slopes in
    // the view plane. Back-facing facets contribute no visible area.
    float tilt=1.73205*max(0.0,viewSlopeRms);
    float projected=tilt*sqrt(max(0.0,1.0-cosine*cosine));
    vec3 area=max(vec3(0),cosine+vec3(-projected,0,projected))*vec3(1,4,1);
    float norm=inversesqrt(1.0+tilt*tilt);
    vec3 fresnel=vec3(nativeOceanFresnel((cosine-projected)*norm,1.0,ior),
        nativeOceanFresnel(cosine,1.0,ior),nativeOceanFresnel((cosine+projected)*norm,1.0,ior));
    float total=dot(area,vec3(1));
    return total>1.e-6?dot(fresnel,area)/total:1.0;
}

float nativeOceanSkyCoverage(float elevation,float slopeRms) {
    float halfWidth=clamp(.082+1.6*slopeRms,.082,.30);
    return smoothstep(-1.5*halfWidth,.32*halfWidth,elevation);
}

vec3 nativeOceanSkyTap(vec3 point,vec3 direction,vec3 up,float slopeRms,vec3 secondary,bool parallax) {
    float elevation=dot(direction,up);
    float skyCoverage=nativeOceanSkyCoverage(elevation,slopeRms);
    if(skyCoverage<=0.0)return secondary;
    vec3 ray=nativeUnit(direction-up*min(0.0,elevation),up);
    vec3 sky=parallax?nativeOceanSkySample(point,ray):
        textureLod(reflectedEnvironment,nativeOceanSkyUv(ray),0.0).rgb;
    // Rays below the mean surface are intercepted by other wave facets.
    // Transition over their angular spread instead of repeatedly assigning
    // the brightest horizon texel to every lower-hemisphere direction.
    return mix(secondary,sky,skyCoverage);
}

#ifdef NATIVE_SEA_COMPUTE
#ifndef NATIVE_REFLECTION_PASS
layout(set=2,binding=7,rgba16f) writeonly uniform image2D nextSpread;
#endif
layout(set=2,binding=6,rgba16f) readonly uniform image2D lastSpread;
layout(push_constant) uniform OceanHistory {
    mat4 clip;
    vec4 eyeValid;
    uvec4 work; // first float of compacted water tiles, zero for direct
} history;
vec4 freshSpread=vec4(0.);
uint reflectionBlock;
#ifdef NATIVE_REFLECTION_PASS
layout(set=2,binding=11,rgba16f) writeonly uniform image2D sceneLobe;
vec4 reflectionGuide=vec4(0);
#else
layout(set=2,binding=11,rgba16f) readonly uniform image2D sceneLobe;
ivec2 oceanPixel;
// Reconstruct the geometry correction in linear radiance, preserving full
// resolution Fresnel, environment, whitewater, and the two water interfaces.
bool reconstructLobe(float range,out vec3 correction) {
    ivec2 q=oceanPixel/2;
    ivec2 stepDir=(oceanPixel&1)*2-1;
    vec4 sum=vec4(0);
    for(int i=0;i<4;++i){
        ivec2 offset=ivec2(i&1,i>>1);
        ivec2 tap=q+offset*stepDir;
        if(any(lessThan(tap,ivec2(0)))||any(greaterThanEqual(tap,imageSize(sceneLobe))))continue;
        vec4 v=imageLoad(sceneLobe,tap);
        float w=(i==0?9.:(i==3?1.:3.))*(1.-smoothstep(.002,.014,abs(v.w-range)/range));
        sum+=vec4(v.xyz,1.)*w;
    }
    correction=sum.rgb/max(sum.w,.001);
    return sum.w>1.;
}
#endif
// Positive range marks a sky spread, negative range a reflection delta,
// zero an invalid witness. Reuse the same half-resolution allocation and
// write exactly one sample per 2x2. No propagation of borrowed radiance.
vec4 oceanWitness(vec3 point) {
    if(history.eyeValid.w==0.)return vec4(0);
    vec4 clip=history.clip*vec4(point,1.);
    if(clip.w<=0.)return vec4(0);
    vec2 uv=.5+.5*clip.xy/clip.w;
    if(any(lessThan(uv,vec2(0)))||any(greaterThanEqual(uv,vec2(1))))return vec4(0);
#ifdef NATIVE_REFLECTION_PASS
    ivec2 extent=textureSize(sceneDepth,0);
#else
    ivec2 extent=imageSize(waterResult);
#endif
    ivec2 tile=min(ivec2(uv*vec2(extent)),extent-1)/2;
    vec4 old=imageLoad(lastSpread,tile);
    float range=length(point-history.eyeValid.xyz);
    float tolerance=old.w<0.?max(.08,.003*range):max(.06,.002*range);
    return abs(abs(old.w)-range)<=tolerance?old:vec4(0);
}
#endif

vec3 nativeOceanReflection(vec3 point,vec3 direction,vec3 up,float slopeRms,vec3 secondary,vec3 surfaceWind,vec4 witness) {
    vec3 lateral=nativeUnit(cross(up,direction),vec3(-surfaceWind.y,0,surfaceWind.x));
    vec3 vertical=nativeUnit(cross(direction,lateral),up);
    vec3 wind=vec3(surfaceWind.x,0,surfaceWind.y);
    float alignment=dot(lateral,wind);
    float spreadBias=.42*smoothstep(3.0,18.0,surfaceWind.z)*(2.0*alignment*alignment-1.0);
    float span=min(.40,2.0*slopeRms);
    float lateralSpan=span*sqrt(1.0+spreadBias);
    float verticalSpan=span*sqrt(1.0-spreadBias);
    vec3 centre=nativeOceanSkyTap(point,direction,up,slopeRms,secondary,true);
    vec3 lightning=nativeLightningSkyGlow(point,direction)*nativeOceanSkyCoverage(dot(direction,up),slopeRms);
    if(NATIVE_OCEAN_FRAME.spectral.z==0u||span<=.012)return centre+lightning;
#ifdef NATIVE_SEA_COMPUTE
    // One generation only. A borrowed texel never republishes the same lobe.
    if(witness.w>0.&&all(lessThanEqual(abs(witness.rgb-centre),.025*abs(centre)+.00001)))
        return .32*centre+.68*witness.rgb+lightning;
#endif
    // The central tap receives positional correction. Spread taps estimate
    // the specular lobe over both tangent axes in the cached environment.
    vec3 spread=nativeOceanSkyTap(point,nativeUnit(direction+lateralSpan*lateral,direction),up,slopeRms,secondary,false)+
        nativeOceanSkyTap(point,nativeUnit(direction-lateralSpan*lateral,direction),up,slopeRms,secondary,false)+
        nativeOceanSkyTap(point,nativeUnit(direction+verticalSpan*vertical,direction),up,slopeRms,secondary,false)+
        nativeOceanSkyTap(point,nativeUnit(direction-verticalSpan*vertical,direction),up,slopeRms,secondary,false);
#ifdef NATIVE_SEA_COMPUTE
    float rangeM=length(point-voxelFrame.eye.xyz);
    if(rangeM<65000.)freshSpread=vec4(min(.25*spread,vec3(65000.)),rangeM);
#endif
    return .32*centre+.17*spread+lightning;
}

#include "native_voxel_ocean_short_waves.glsl"

float nativeOceanNoise(vec2 point) {
    ivec2 origin=ivec2(floor(point));
    vec2 t=fract(point);
    t=t*t*(3.0-2.0*t);
    float value=0.0;
    for(int y=0;y<2;++y)for(int x=0;x<2;++x) {
        uvec2 cell=uvec2(origin+ivec2(x,y))&4095u;
        uint hash=(cell.x*1597334677u)^(cell.y*3812015801u);
        hash=(hash^(hash>>16))*2246822519u;
        float randomValue=float(hash^(hash>>13))*(1.0/4294967296.0);
        value+=randomValue*(x==0?1.0-t.x:t.x)*(y==0?1.0-t.y:t.y);
    }
    return value;
}

float nativeOceanWakeLace(NativeOceanHit hit,float density) {
    if(density<=.008)return 0.0;
    vec2 wind=NATIVE_OCEAN_FRAME.wind.xy,across=vec2(-wind.y,wind.x);
    vec2 point=hit.position.xz+hit.normal.xz*.34;
    vec2 chart=vec2(dot(point,wind),dot(point,across))-NATIVE_OCEAN_FRAME.foamPattern.xy*vec2(8.333333,4.166667);
    float footprint=nativeOceanWaveFootprint(hit.projectedFootprint,across);
    float visibility=1.0-smoothstep(.27,1.25,footprint);
    if(visibility<=0.0)return density*.67;
    float sheets=nativeOceanNoise(chart*vec2(.86,1.09)+vec2(18,3));
    float cells=nativeOceanNoise(vec2(chart.x*.8+chart.y*.61,chart.y*1.23-chart.x*.53)*2.22);
    float crest=smoothstep(.23,.43,.5+hit.crest*.72-.22*density);
    float openings=smoothstep(.37-.15*density,.75-.17*density,.71*sheets+.22*cells+.07*crest);
    float resolved=clamp(density*(.16+2.44*openings),0.0,.95);
    return mix(density*.67,resolved,visibility);
}

#include "native_voxel_water_exchange.glsl"

float nativeOceanBottomConfidence(float datumDepth) {
    float cutoff=NATIVE_OCEAN_FRAME.foamPattern.z;
    // The continuation under the ortho is approximate. Fade its radiance
    // before the visible extent of the floor ends.
    return cutoff>0.0?1.0-smoothstep(.15*cutoff,.94*cutoff,datumDepth):1.0;
}

#ifdef NATIVE_OCEAN_SOLID_REFLECTION
// The fallback ray can see the ends of the estimated terrain columns.
// Apply the same bed confidence as the raster-depth witness, without
// suppressing real immersed objects such as hulls or submerged debris.
float nativeWaterSolidWeight(NativeVoxelQueryHit solid,vec3 point,bool mirror) {
    float depth=nativeOceanDatum(point.xz).x-point.y;
    if(mirror)return 1.-smoothstep(.0,.055,depth);
    if(depth<=0.)return 0.;
    if(view.instances[solid.instance].flags.y==0u)return 1.;
    return nativeOceanBottomConfidence(depth);
}
#endif

vec2 nativeOceanFoam(NativeOceanHit hit,vec3 surfaceWind,float shortCrest,float bottomDepth) {
    float wind=max(0.0,surfaceWind.z);
    float windBreaking=smoothstep(4.3,8.5,wind);
    float distantCoverage=min(.16,2.95e-6*pow(wind,3.52))*windBreaking*NATIVE_OCEAN_FRAME.scattering.w;
    float crestResolved=1.0-smoothstep(.55,5.0,hit.footprint);
    float shallow=bottomDepth>=0.0?(1.0-smoothstep(.28,1.65,bottomDepth)):0.0;
    float surge=smoothstep(.005,.115,hit.crest)*shallow;
    if(NATIVE_OCEAN_FRAME.foamPattern.z>0.0) {
        // Tie shallow break-up to the resolved wave crest and compression.
        // A shallow floor alone does not deposit a band of foam.
        float compression=smoothstep(.005,.085,hit.crestCompression);
        surge*=nativeOceanBottomConfidence(bottomDepth)*mix(.12,1.0,compression);
    }
    if(crestResolved<=0.0||distantCoverage+surge<=0.0)return vec2(distantCoverage+surge*.08,0.0);
    float localScale=max(.006,sqrt(hit.foamHistory.z));
    float crest=hit.crest+clamp(.18*shortCrest,-.60*localScale,.60*localScale);
    float storm=smoothstep(5.5,19.0,wind);
    float fresh=smoothstep(mix(1.0,.68,storm),mix(2.05,1.72,storm),crest/localScale)*
        smoothstep(.004,.15,hit.crestCompression);
    vec2 age=smoothstep(vec2(.96,1.12),vec2(2.15,2.50),hit.foamHistory.xy/localScale);
    float distant=(1.0-crestResolved)*distantCoverage;
    if(fresh+age.x+age.y+surge==0.0)return vec2(distant,0);
    // A breaking crest exposes a sheet. Where that crest used to be,
    // sparse surface films remain above a wider patch of entrained air.
    vec2 along=NATIVE_OCEAN_FRAME.wind.xy,across=vec2(-along.y,along.x);
    vec2 chart=vec2(dot(hit.position.xz,along),dot(hit.position.xz,across))*vec2(.12,.24)-
        NATIVE_OCEAN_FRAME.foamPattern.xy;
    // A single thresholded value-noise cell makes a rectangular patch
    // of air under an otherwise smooth swell. Shear the two independent
    // turbulence scales before thresholding. All transforms remain periodic
    // with the 4096-cell drift wrapping used on the CPU.
    vec2 eddy=vec2(nativeOceanNoise(mat2(2.,1.,-1.,2.)*chart),
                    nativeOceanNoise(mat2(2.,-3.,3.,2.)*chart+vec2(13,7)))-.5;
    vec2 film=chart+eddy*vec2(.22,.26)+hit.normal.xz*.18;
    float clump=nativeOceanNoise(mat2(1.,-1.,1.,1.)*film);
    float sheet=nativeOceanNoise(mat2(7.,2.,-1.,4.)*film+vec2(11,4));
    float streak=nativeOceanNoise(mat2(3.,-1.,3.,11.)*film+vec2(2,15));
    float sheetCover=smoothstep(.58-.24*storm,.94-.24*storm,.29*clump+.43*sheet+.28*streak);
    float crestFace=smoothstep(-.09,.06,dot(hit.normal.xz,along));
    float core=fresh*sheetCover*mix(.44,.98,crestFace);
    float films=dot(age,vec2(.65,.32))*smoothstep(.36,.73,.28*clump+.72*streak);
    float wetFraction=.58,rim=.30;
    float fineWidth=max(nativeOceanWaveFootprint(hit.projectedFootprint,along)*2.3,
                        nativeOceanWaveFootprint(hit.projectedFootprint,across)*3.1);
    float detail=1.0-smoothstep(.18,.95,fineWidth);
    if(detail>0.0) {
        vec2 p=vec2(16.0*film.x+5.0*film.y,5.0*film.x-13.0*film.y)+
            vec2(2.2*streak,1.7*sheet);
        float pores=.67*nativeOceanNoise(p)+
            .33*nativeOceanNoise(vec2(p.x+p.y,p.y-p.x)+vec2(9,27));
        float antialias=.035+.28*fineWidth;
        wetFraction=mix(wetFraction,smoothstep(.22-antialias,.75+antialias,pores),detail);
        rim=mix(rim,1.0-smoothstep(.025,.12+antialias,abs(pores-.46)),detail);
    }
    float live=core*mix(.17,.89,wetFraction);
    float lace=films*rim*(.18+.18*storm);
    // Wind drives the open-water whitecap fraction, not a binary
    // activation of all positive crest history. Surf remains depth driven.
    float gain=crestResolved*windBreaking*NATIVE_OCEAN_FRAME.scattering.w*
        mix(.12,1.,smoothstep(.003,.085,distantCoverage));
    float whitewater=distant+gain*(live+(1.0-live)*lace);
    return vec2(1.0-(1.0-whitewater)*(1.0-surge*mix(.08,.52,wetFraction)),gain*films*(.22+.52*wetFraction+.26*rim));
}

float nativeOceanDirectVisibility(vec3 point,vec3 normal) {
    float distance=(voxelFrame.cameraClip*vec4(point,1)).w;
    if(distance>=voxelFrame.shadowEnds.w)return 1.0;
    uint level=distance<voxelFrame.shadowEnds.x?0u:distance<voxelFrame.shadowEnds.y?1u:distance<voxelFrame.shadowEnds.z?2u:3u;
    bool covered;
    float visibility=nativeVirtualSunSample(level,point,normal,covered);
    while(!covered&&level<3u)visibility=nativeVirtualSunSample(++level,point,normal,covered);
    return visibility;
}

vec3 nativeWaterAppearance(vec2 position,vec3 original,vec3 irradiance,float ior) {
    vec4 chart=voxelFrame.waterAppearanceChart;
    if(chart.z<=0.0)return original;
    vec2 uv=(position-chart.xy)*chart.zw;
    if(any(lessThanEqual(uv,vec2(0)))||any(greaterThanEqual(uv,vec2(1))))return original;
    vec2 cell=clamp(uv*64.0-.5,vec2(0),vec2(63));
    ivec2 lo=ivec2(floor(cell)),hi=min(lo+1,ivec2(63));
    vec2 fraction=fract(cell);
    vec4 top=mix(unpackUnorm4x8(voxelFrame.waterAppearance[lo.y*64+lo.x]),
                 unpackUnorm4x8(voxelFrame.waterAppearance[lo.y*64+hi.x]),fraction.x);
    vec4 bottom=mix(unpackUnorm4x8(voxelFrame.waterAppearance[hi.y*64+lo.x]),
                    unpackUnorm4x8(voxelFrame.waterAppearance[hi.y*64+hi.x]),fraction.x);
    // The chart stores premultiplied colour. Fade all four components
    // together over two texels to avoid a rectangular transition offshore.
    vec2 border=min(uv,1.-uv);
    vec4 sampleColor=mix(top,bottom,fraction.y)*smoothstep(0.,2./64.,min(border.x,border.y));
    // The photograph describes the ambient body. Additional suspended
    // matter must still affect the deep-water result under the same lights.
    float chartWeight=exp(-3.*localOptics.x);
    return original*(1.0-chartWeight*sampleColor.a)+chartWeight*sampleColor.rgb*
        voxelFrame.waterAppearanceOptics.x*irradiance/(ior*ior);
}

vec3 nativeOceanDeepRadiance(vec3 up) {
    float ior=clamp(NATIVE_OCEAN_FRAME.absorption.w,1.01,2.0);
    vec3 solar=nativeSunAt(voxelFrame.eye.xyz)*max(dot(up,voxelFrame.sunDirection.xyz),0.0);
    vec3 lunar=voxelFrame.moonRadiance.rgb*max(dot(up,voxelFrame.moonDirection.xyz),0.0);
    vec3 sky=nativeSkyIrradianceAt(voxelFrame.eye.xyz);
    vec3 deep=deepWaterRadiance(nativeWaterAbsorption(),nativeWaterScattering(),
                                sky,solar+lunar,ior);
    return nativeWaterAppearance(voxelFrame.eye.xz,deep,sky*nativeOceanPi+solar+lunar,ior);
}

vec3 nativeOceanUnderwaterRadiance(vec3 opaqueRadiance,
                                   float waterDistance,vec3 unitRay) {
    vec3 eye=voxelFrame.eye.xyz;
    vec2 range=vec2(0.0,-2.e7);
    if(!nativeOceanSlab(eye.x,unitRay.x,NATIVE_OCEAN_FRAME.region.y,range)||
       !nativeOceanSlab(eye.z,unitRay.z,NATIVE_OCEAN_FRAME.region.y,range))return opaqueRadiance;
    float mediumExit=-range.y;
    if(unitRay.y<-.00001)mediumExit=min(mediumExit,(NATIVE_OCEAN_FRAME.region.z-eye.y)/unitRay.y);
    float distance=waterDistance<0.0?mediumExit:min(waterDistance,mediumExit);
    vec3 datum=nativeOceanDatum(eye.xz);
    vec3 up=nativeUnit(vec3(-datum.y,1,-datum.z),vec3(0,1,0));
    float ior=clamp(NATIVE_OCEAN_FRAME.absorption.w,1.01,2.0);
    resolveWaterZone(eye.xz);
    vec3 deep=nativeOceanDeepRadiance(up)*ior*ior;
    vec3 extinction=nativeWaterAbsorption()+nativeWaterScattering();
    return mix(deep,max(opaqueRadiance,vec3(0)),exp(-extinction*max(0.0,distance)));
}

vec3 nativeOceanWaterColumn(vec3 background,float distance,vec3 waterRay,vec3 up,
                             vec3 extinction,vec3 solar,vec3 sky,vec3 deep,float ior,float focus) {
    float solarCosine=max(dot(up,voxelFrame.sunDirection.xyz),0.0);
    vec3 incident=refract(-voxelFrame.sunDirection.xyz,up,1.0/ior);
    float cosine=clamp(dot(incident,-waterRay),-1.0,1.0);
    const float g=.55, schlick=1.55*g-.55*g*g*g;
    float denominator=1.0-schlick*cosine;
    float phase=(1.0-schlick*schlick)/(denominator*denominator);
    // The deep radiance is angle-averaged. Keep a bounded directional
    // component in short water paths where the sun and bottom are resolved.
    vec3 opticalDepth=extinction*distance;
    vec3 transmission=exp(-opticalDepth);
    vec3 directional=deep*min(vec3(.24),.17*solar/max(vec3(.04),sky*nativeOceanPi+solar))*
        (.95-nativeOceanFresnel(solarCosine,1.0,ior))*(phase-1.0);
    float directShare=dot(solar/max(vec3(.001),solar+sky*nativeOceanPi),vec3(.2126,.7152,.0722));
    float sunPath=distance*max(0.,-dot(waterRay,up))/max(.55,-dot(incident,up));
    vec3 downLight=mix(vec3(1.),exp(-extinction*sunPath)*focus,directShare);
    return mix(deep+directional*transmission,max(background,vec3(0))*downLight,transmission);
}

// Replace only the fraction of diffuse sky subtended by nearby rocks or
// hulls. Opaque depth/colour precede water, so no whitewater feeds back.
// The independent specular ray continues to handle a reflected silhouette.
vec3 nativeShoreIrradiance(ivec2 pixel,NativeOceanHit hit,vec3 up,vec3 sky) {
    float strength=1.-smoothstep(18.,62.,hit.distance);
    if(strength<=0. || hit.underwater || NATIVE_OCEAN_FRAME.spectral.w==0u)return sky;
    ivec2 size=textureSize(sceneDepth,0);
    const ivec2 sectors[8]=ivec2[8](ivec2(1,0),ivec2(1,1),ivec2(0,1),ivec2(-1,1),
        ivec2(-1,0),ivec2(-1,-1),ivec2(0,-1),ivec2(1,-1));
    vec3 balance=vec3(0.);
    for(int i=0;i<8;++i) {
        vec3 sampleLight=sky;
        float horizon=0.;
        for(int j=0;j<2;++j) {
            ivec2 q=pixel+sectors[i]*(j==0?3:11);
            if(any(lessThan(q,ivec2(0)))||any(greaterThanEqual(q,size)))continue;
            float depth=texelFetch(sceneDepth,q,0).r;
            if(depth<=0.)continue;
            vec3 offset=nativeOceanDepthPoint(q,depth,size)-hit.position;
            float distanceM=length(offset);
            float rise=dot(offset,up)-max(.012,.36*hit.footprint);
            if(distanceM>=2.8||rise<=0.)continue;
            float elevation=rise/max(distanceM,.001);
            float weight=elevation*elevation*(1.-smoothstep(.40,2.8,distanceM));
            if(weight<=horizon)continue;
            horizon=weight;
            sampleLight=clamp(texelFetch(sceneColor,q,0).rgb,vec3(0.),2.*sky);
        }
        balance+=horizon*(sampleLight-sky);
    }
    return sky+(.87/8.)*strength*balance;
}

vec3 nativeOceanRadiance(ivec2 pixel,NativeOceanHit hit,vec3 unitRay,
                         vec3 opaqueRadiance,float behindDistance,float bottomDepth) {
    resolveWaterZone(hit.position.xz);
    vec3 opticalNormal=nativeUnit(hit.normal+hit.normal.y*vec3(hit.filteredSlope.x,0.0,hit.filteredSlope.y),hit.normal);
    vec3 normal=opticalNormal,view=-unitRay;
    vec3 datum=nativeOceanDatum(hit.position.xz);
    vec3 up=nativeUnit(vec3(-datum.y,1,-datum.z),vec3(0,1,0));
    float ior=clamp(NATIVE_OCEAN_FRAME.absorption.w,1.01,2.0);
    vec3 absorption=nativeWaterAbsorption(),scattering=nativeWaterScattering();
    vec3 extinction=absorption+scattering;
    vec3 sunlight=nativeSunAt(hit.position);
    if(max(max(sunlight.r,sunlight.g),sunlight.b)>1.e-5)
        sunlight*=nativeOceanDirectVisibility(hit.position,up);
    vec3 solar=sunlight*max(dot(up,voxelFrame.sunDirection.xyz),0.0);
    vec3 lunar=voxelFrame.moonRadiance.rgb*max(dot(up,voxelFrame.moonDirection.xyz),0.0);
    vec3 sky=nativeShoreIrradiance(pixel,hit,up,nativeWeatherSky(hit.position,up));
    vec3 deep=deepWaterRadiance(absorption,scattering,sky,solar+lunar,ior);
    deep=nativeWaterAppearance(hit.position.xz,deep,sky*nativeOceanPi+solar+lunar,ior);
    float slopeVariance=hit.slopeVariance;
    vec3 surfaceWind=nativeOceanSurfaceWind();
    float resolvedVariance;
    float shortCrest=nativeOceanCapillary(hit,surfaceWind,normal,slopeVariance,resolvedVariance);
    nativeWaterCrossSea(hit,surfaceWind,normal,slopeVariance,resolvedVariance);
    nativeCurrentDetail(hit,normal,slopeVariance);
    nativeWaterContactRipples(hit,normal,hit.depositedFoam);

    if(hit.underwater) {
        vec3 face=-normal;
        float incidence=clamp(dot(face,view),0.0,1.0);
        float sineSquared=ior*ior*(1.0-incidence*incidence);
        float transition=clamp(.028+.55*sqrt(max(0.0,slopeVariance)),.028,.085);
        float window=1.0-smoothstep(1.0-transition,1.0+transition,sineSquared);
        vec3 underwaterDeep=deep*ior*ior;
        vec3 radiance=underwaterDeep;
        if(window>0.0) {
            vec3 refracted=nativeUnit(ior*(unitRay+face*incidence)-face*sqrt(max(.000015,1.0-sineSquared)),up);
            vec3 transmission=nativeOceanSkySample(hit.position,refracted);
            NativeOceanScreenHit emerging=nativeOceanTraceScene(hit.position+up*.035,refracted,120.0,0.0,1.0,1.0);
            transmission=mix(transmission,emerging.color,emerging.confidence);
            float energy=1.0-nativeOceanFresnel(max(incidence,sqrt(max(0.0,1.0-(1.0-.35*transition)/(ior*ior)))),ior,1.0);
            radiance=mix(underwaterDeep,transmission*ior*ior,window*energy);
        }
        return mix(underwaterDeep,radiance,exp(-extinction*hit.distance));
    }

    float rain=voxelFrame.precipitation.x;
    float snow=voxelFrame.precipitation.y;
    if(rain>0.0||snow>0.0) {
        float rainImpact=1.0-exp(-.083*rain);
        float snowImpact=1.0-exp(-.24*snow);
        // Individual rain rings turn into statistical roughness below pixel
        // resolution. Falling snow has a weaker water-surface response.
        slopeVariance+=.0015*rainImpact+.00012*snowImpact;
        if(rainImpact>0.0&&hit.footprint<.14&&hit.distance<80.0) {
            vec2 ripple=rainImpactSlope(hit.position.xz,voxelFrame.precipitation.z,rainImpact,hit.footprint)*
                (1.0-smoothstep(42.0,80.0,hit.distance));
            normal=nativeUnit(normal+vec3(-ripple.x,0.0,-ripple.y),normal);
        }
    }

    // Blend back to the visible macro surface on grazing, partly covered
    // facets. Using the flat datum here would erase the underlying swell.
    float hemisphere=dot(normal,view);
    if(hemisphere<.035) {
        vec3 macro=nativeUnit(mix(up,hit.normal,smoothstep(.005,.065,dot(hit.normal,view))),up);
        normal=nativeUnit(mix(macro,normal,smoothstep(-.05,.035,hemisphere)),macro);
    }
    float nv=max(dot(normal,view),.001);
    float surfaceFresnel=nativeOceanFresnel(nv,1.0,ior);
    float shelter=localOptics.w;
    float base=clamp(max(NATIVE_OCEAN_FRAME.wind.w,.058+.0105*surfaceWind.z)*sqrt(shelter),.045,.32);
    float roughness=clamp(sqrt(sqrt(base*base*base*base+slopeVariance)),.04,.85);
    // Resolve the coherent water shape, and transfer small-scale normal
    // energy to the environment BRDF at grazing angles. Preserve the
    // finite-disc sun/moon calculation on the detailed normal below.
    float skyDetail=mix(.37,.83,smoothstep(.035,.42,max(0.0,dot(up,view))));
    float macroFacing=dot(opticalNormal,view);
    vec3 facingMacro=nativeUnit(mix(up,opticalNormal,smoothstep(-.025,.06,macroFacing)),up);
    vec3 skyNormal=nativeUnit(mix(facingMacro,normal,skyDetail),normal);
    float skySlope=sqrt(.5*(slopeVariance+resolvedVariance*(1.0-skyDetail*skyDetail)+base*base*base*base));
    float skyFresnel=nativeOceanMeanFresnel(max(0.0,dot(skyNormal,view)),ior,skySlope);
    const float hemisphericWaterFresnel=.0664;
    vec3 secondary=mix(deep,sky,hemisphericWaterFresnel);
    vec4 witness=vec4(0);
#ifdef NATIVE_SEA_COMPUTE
    // Reproject once for both the broad sky and secondary scene reflection.
    witness=oceanWitness(hit.position);
#endif
    vec3 reflected=nativeOceanReflection(hit.position,reflect(unitRay,skyNormal),up,skySlope,secondary,surfaceWind,witness);
    // Geometry rays use the coherent component of the capillary normal;
    // resolved fine detail still modulates the sky and direct reflection.
    float coherentDetail=mix(.78,.43,smoothstep(.075,.6,hit.footprint));
    coherentDetail*=mix(.64,1.,smoothstep(.04,.48,dot(up,view)));
    vec3 sceneNormal=nativeUnit(mix(hit.normal,normal,coherentDetail),normal);
    vec3 reflectionRay=reflect(unitRay,sceneNormal);
    float skyVisibility=smoothstep(-.025,.025,dot(reflectionRay,up));
    vec3 through=deep;
    float focus=nativeWaterFocus(hit,solar,sky,bottomDepth,nativeOceanBottomConfidence(bottomDepth));
    vec3 refracted=refract(unitRay,sceneNormal,1.0/ior);
    float opticalLength=0.0;
    if(behindDistance>=0.0) {
        float rayDepth=max(0.0,-dot(unitRay,up));
        float waterDepth=max(.04,-dot(refracted,up));
        opticalLength=max(0.0,behindDistance*rayDepth/waterDepth);
        // Depth is relative to the datum, but attenuation starts at the
        // moving interface. At grazing incidence the opaque sample can be
        // far beyond the refracted path. Limit it to the visible contact.
        if(bottomDepth>=0.0)opticalLength=min(behindDistance,
            max(0.,bottomDepth+hit.position.y-datum.x)/waterDepth);
        float confidence=nativeOceanBottomConfidence(bottomDepth);
        if(confidence>0.0) {
            through=nativeOceanWaterColumn(opaqueRadiance,opticalLength,refracted,up,extinction,solar,sky,deep,ior,focus);
            through=mix(deep,through,confidence);
        }
    }
    // One secondary query kernel serves both sides of the interface.
    // Delay expensive secondary lighting until the hit passes the water
    // side and radiance weight tests. Preserve the original ray intervals.
    // Bound the contribution of a scene reflection after lobe filtering
    // and the final Fresnel blend. Keep coherent near-hull contacts.
    float screenWeight=skyVisibility*(1.-smoothstep(.30,.67,roughness));
    float importance=screenWeight*skyFresnel;
    float budget=max(1.-smoothstep(15.,60.,hit.distance),
        smoothstep(.004,.12,importance)*(1.-smoothstep(.26,.62,roughness)));
    bool reflectScene=importance>.0005&&surfaceFresnel>.025&&hit.distance<2400.;
#ifdef NATIVE_SEA_COMPUTE
    vec3 currentSky=reflected;
#ifdef NATIVE_REFLECTION_PASS
    if(!reflectScene||hit.distance<24.||hit.underwater)return vec3(0);
#else
    vec3 delta;
    if(reflectScene&&hit.distance>=24.&&hit.depositedFoam<.01&&roughness>.075&&
        reconstructLobe(hit.distance,delta)) {
        reflected=max(vec3(0),reflected+delta);
        reflectScene=false;
    }
    // Refresh coherent 8x8 blocks instead of diverging every wavefront.
    // The previous block supplies half-resolution witnesses. Smooth or
    // high-contribution water, contacts and disocclusions always trace.
    bool coarse=reflectScene&&hit.distance>60.&&hit.depositedFoam<.01&&
                roughness>.105&&importance<.28;
    bool refresh=voxelFrame.waterCounts.z==3u||((reflectionBlock^history.work.y)&1u)==0u;
    if(coarse&&!refresh&&witness.w<0.&&
       all(lessThanEqual(abs(witness.rgb),.065*abs(currentSky)+.00001))) {
        reflected+=witness.rgb;
        reflectScene=false;
    }
#endif
#endif
#ifdef NATIVE_REFLECTION_PASS
    const bool transmitScene=false;
#else
    bool transmitScene=hit.distance<350.0&&surfaceFresnel<.86;
#endif
    for(int path=reflectScene?0:1;path<(transmitScene?2:1);++path) {
        bool mirror=path==0;
        float range=mirror?clamp(90.0+1.3*hit.distance,90.0,1600.0):
            (behindDistance>=0.0?clamp(3.0+1.5*opticalLength,3.0,95.0):75.0);
        vec3 ray=mirror?reflectionRay:refracted;
        NativeOceanScreenHit sampleHit=nativeOceanTraceScene(hit.position+up*(mirror?.04:-.035),
            ray,range,mirror?roughness:0.,mirror?1.:-1.,mirror?budget:1.);
#ifdef NATIVE_OCEAN_SOLID_REFLECTION
        float voxelWeight=skyVisibility*(1.-smoothstep(.22,.40,roughness));
        bool trace=mirror?(voxelWeight*skyFresnel>.001&&hit.distance<450.0&&dot(ray,up)<.55):hit.distance<100.0;
        if(sampleHit.confidence<.65&&trace) {
            float reach=mirror?min(range,mix(96.,260.,budget)):range;
            vec3 origin=hit.position+up*(mirror?.045:-.041);
            NativeVoxelQueryHit solid=nativeVoxelTraceClosest(origin,ray,0.,reach,queryOpaque);
            if(solid.instance!=queryInvalidInstance) {
                vec3 position=fma(ray,vec3(solid.distance),origin);
                float travel=distance(position,hit.position);
                float weight=mirror?voxelWeight*
                    (1.-smoothstep(.64,1.,travel/reach)):(1.-smoothstep(.70,1.,travel/reach));
                weight*=nativeWaterSolidWeight(solid,position,mirror);
                if(weight>0.) {
                    vec3 radiance=nativeSolidSecondaryRadiance(solid,position,-ray);
                    if(mirror) {
                        vec3 medium;
                        reflected=mix(reflected,nativeAirTransmissionAt(hit.position,radiance,position,medium),weight);
                    } else {
                        through=mix(through,nativeOceanWaterColumn(radiance,travel,ray,up,extinction,solar,sky,deep,ior,focus),weight);
                    }
                }
            }
        }
#endif
        if(mirror) {
            reflected=mix(reflected,sampleHit.color,screenWeight*sampleHit.confidence);
        } else if(sampleHit.confidence>0.0) {
            vec3 sampleColor=nativeOceanWaterColumn(sampleHit.color,sampleHit.travel,ray,up,extinction,solar,sky,deep,ior,focus);
            sampleColor=mix(deep,sampleColor,nativeOceanBottomConfidence(sampleHit.datumDepth));
            through=mix(through,sampleColor,sampleHit.confidence);
        }
    }
#ifdef NATIVE_REFLECTION_PASS
    reflectionGuide=vec4(clamp(reflected-currentSky,vec3(-65000.),vec3(65000.)),hit.distance);
    return vec3(0);
#elif defined(NATIVE_SEA_COMPUTE)
    if(coarse&&refresh)freshSpread=vec4(clamp(reflected-currentSky,vec3(-65000.),vec3(65000.)),-hit.distance);
#endif
    vec3 value=mix(through,reflected,skyFresnel);
    value+=nativeOceanGlint(normal,voxelFrame.sunDirection.xyz,view,sunlight,surfaceWind,
        roughness,ior,voxelFrame.atmosphere.z);
    value+=nativeOceanGlint(normal,voxelFrame.moonDirection.xyz,view,voxelFrame.moonRadiance.rgb,surfaceWind,
        roughness,ior,voxelFrame.atmosphere.w);

    vec2 whitewater=nativeOceanFoam(hit,surfaceWind,shortCrest,bottomDepth);
    vec2 surf=nativeWaterRunup(hit,bottomDepth,hit.position.y-datum.x,surfaceWind.z);
    whitewater=1.-(1.-whitewater)*(1.-surf);
    whitewater=clamp(whitewater*localOptics.y,vec2(0),vec2(1));
    float aeration=clamp(hit.depositedFoam,0.0,.98);
    float foam=1.0-(1.0-whitewater.x)*(1.0-nativeOceanWakeLace(hit,aeration));
    // Foam follows the local water slope and receives the same sun, clouds,
    // and hull shadow as the adjacent water. Wet margins pass some water
    // colour instead of adding a uniform white opacity band.
    float foamSun=max(dot(hit.normal,voxelFrame.sunDirection.xyz),0.0);
    float foamMoon=max(dot(hit.normal,voxelFrame.moonDirection.xyz),0.0);
    vec3 diffuseRadiance=sky+
        (foamSun*sunlight+foamMoon*voxelFrame.moonRadiance.rgb)/nativeOceanPi;
    // Submerged bubble clouds scatter light through the coloured water.
    // Only exposed strands behave like the brighter diffuse foam layer.
    vec3 aeratedWater=diffuseRadiance*vec3(.112,.177,.193)+.57*value;
    value=mix(value,aeratedWater,(1.0-(1.0-aeration)*(1.0-whitewater.y))*(.56-.20*skyFresnel));
    float foamBody=smoothstep(.12,.67,foam);
    vec3 foamRadiance=diffuseRadiance*mix(vec3(.48,.52,.55),vec3(.77,.80,.82),foamBody);
    return nativeAirTransmission(mix(value,foamRadiance,foam*mix(.62,1.0,foamBody)),hit.position);
}

#endif
