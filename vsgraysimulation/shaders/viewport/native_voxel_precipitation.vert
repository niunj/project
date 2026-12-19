#version 450
#extension GL_GOOGLE_include_directive : require
#include "native_voxel.glsl"
#include "native_voxel_ocean_sky_coords.glsl"
#include "native_voxel_hydrometeors.glsl"
#define NATIVE_ATMOSPHERE_NO_TEXTURES
#include "native_voxel_atmosphere.glsl"

layout(location=0) out vec2 particleUv;
layout(location=1) out vec3 particleRadiance;
layout(location=2) flat out vec4 particleOptics;
layout(location=3) flat out vec4 receiverSolar;

layout(set=2,binding=3) uniform sampler2D breakerHistory;

float sprayRandom(uint n) {
    n=(n^(n>>16))*2246822519u;
    n=(n^(n>>13))*3266489917u;
    return float(n^(n>>16))*2.3283064e-10;
}
void sprayVertex(uint instance) {
    uint i=instance/96u;
    vec4 start,kick,lipParticle=vec4(0),lipVelocity=vec4(0);
    bool spindrift=false;
    if(i>=voxelFrame.surfaceCounts.w) {
        uint index=instance-96u*voxelFrame.surfaceCounts.w;
        // Four staggered half-metre samples per metre. Discard dry and
        // unbroken sites in the vertex stage without copying a list to CPU.
        uint cell=index/8u;
        ivec2 pixel=ivec2(cell%320u,cell/320u);
        vec4 hit=texelFetch(breakerHistory,pixel+ivec2(0,320),0);
        spindrift=index%8u<3u;
        if(spindrift) {
            // Fine spindrift leaves the *moving* liquid lip. Read its own
            // lifetime even after the source cell has stopped breaking.
            ivec2 slot=pixel+ivec2(0,(index%8u==2u)?1280:640);
            lipVelocity=texelFetch(breakerHistory,slot+ivec2(0,320),0);
            if(lipVelocity.w<.18)return;
            lipParticle=texelFetch(breakerHistory,slot,0);
        } else if(hit.z<.14)return;
        vec2 location=voxelFrame.surfaceOrigin.xy+.5*vec2(pixel);
        vec2 drift=vec2(cos(hit.w),sin(hit.w));
        start=vec4(location,hit.x,hit.y);
        kick=vec4(drift*(1.+2.6*hit.z),1.65+3.95*hit.z,hit.z);
    } else {
        start=voxelFrame.waterSpray[i*2u];kick=voxelFrame.waterSpray[i*2u+1u];
    }
    bool bow=start.w<0.;
    // Use world position and local droplet index, not the scrolling chart index.
    uint hashXZ=floatBitsToUint(start.x)*1664525u+floatBitsToUint(start.y)*1013904223u;
    uint seed=(bow?instance%96u:(instance-96u*voxelFrame.surfaceCounts.w)%8u)*8191u+(bow?i:hashXZ)*7717u;

    float r=sprayRandom(seed),s=sprayRandom(seed+1u),t=sprayRandom(seed+2u);
    if(spindrift) {
        // A secondary ballistic arc in the translating frame. Do not
        // accelerate a drop twice by applying gravity to both trajectories.
        start.w=lipParticle.w;
        start.z=lipParticle.y;
        kick=vec4(lipVelocity.xz,1.15+.85*lipVelocity.w,lipVelocity.w);
    }
    float age=bow?fract(voxelFrame.surfaceOrigin.z+r):start.w-.11*r;
    if(age<0.)return;
    float rise=kick.z*(.32+.86*s);
    // A finite, moving sheet breaks into fast droplets and slower mist.
    // Emission is distributed along the lip, never at one lattice point.
    vec2 crossJet=normalize(vec2(-kick.y,kick.x)+vec2(1.e-5));
    float span=bow?2.7:.27;
    vec2 lip=crossJet*(2.*sprayRandom(seed+8u)-1.)*span;
    float angle=6.2831853*sprayRandom(seed+11u);
    vec2 spread=vec2(cos(angle),sin(angle))*(.36+1.83*sprayRandom(seed+13u));
    float y=start.z+age*(rise-4.905*age);
    if(spindrift)y=start.z+age*rise;
    if(bow)y+=.32+.15*sin(voxelFrame.surfaceOrigin.z*3.+float(i));
    if(y<0.)return;
    vec2 drift=voxelFrame.ocean.wind.xy*voxelFrame.ocean.wind.z*.11*age*age;
    vec2 pos=start.xy+lip+age*(kick.xy*(.58+.75*t)+spread)+drift;
    if(spindrift)pos=start.xy+lipParticle.xz+.63*lip+age*(.12*kick.xy+.56*spread)+drift;
    vec3 world=vec3(pos.x,voxelFrame.surfaceOrigin.w+y+dot(pos,voxelFrame.ocean.phases[0].zw),pos.y);
    vec4 p=voxelFrame.cameraClip*vec4(world,1.);
    if(p.w<.1)return;
    const vec2 corners[4]=vec2[4](vec2(-1,-1),vec2(1,-1),vec2(-1,1),vec2(1,1));
    vec2 uv=corners[gl_VertexIndex];
    float mist=sprayRandom(seed+6u);
    float size=mix(.012,.125+.085*age,mist*mist*mist);
    size*=spindrift?.39:(bow?1.65:1.12);

    float pixels=max(.66,size*length(vec3(voxelFrame.cameraClip[0].y,voxelFrame.cameraClip[1].y,voxelFrame.cameraClip[2].y))/(2.*voxelFrame.metrics.y*p.w));
    p.xy+=uv*2.*voxelFrame.metrics.xy*p.w*pixels;
    gl_Position=p;
    particleUv=uv;
    float opacity=kick.w*smoothstep(.0,.08,y)*mix(.66,.10,mist)*smoothstep(0.,.06,age);
    opacity*=spindrift?.82*(1.-smoothstep(.18,.55,age)):(bow?.52:.7)*(1.-smoothstep(.68,1.0,age));
    particleOptics=vec4(opacity,2.,0.,r);
    receiverSolar=vec4(world,.24);
    particleRadiance=nativeSkyIrradianceAt(world)*.92+.19*voxelFrame.moonRadiance.rgb;
}

void main() {
    // Three advected sparse voxel windows cover near, middle and far
    // particle footprints. The view selects cells without owning their
    // identity or recycling a short vertical fall loop.
    const uint cellsPerGrid=16u*16u*12u;
    const uint candidatesPerCohort=3u*cellsPerGrid;
    const float spacing[3]=float[3](.84,1.94,4.8);
    uint candidate=uint(gl_InstanceIndex);
    uint index=candidate%candidatesPerCohort;
    uint band=index/cellsPerGrid;
    uint population=candidate/candidatesPerCohort;
    const uint cohortsPerKind=3u;
    bool snow=population>=cohortsPerKind;
    uint cohort=population%cohortsPerKind;
    float rate=snow?voxelFrame.precipitation.y:voxelFrame.precipitation.x;
    particleUv=vec2(0);
    particleRadiance=vec3(0);
    particleOptics=vec4(0);
    receiverSolar=vec4(0);
    gl_Position=vec4(2,2,0,1);
    if(candidate==6u*candidatesPerCohort||candidate==6u*candidatesPerCohort+1u) {
        vec2 corner=vec2(gl_VertexIndex&1,gl_VertexIndex>>1);
        gl_Position=vec4(corner*2.-1.,.5,1.);
        particleOptics.y=candidate==6u*candidatesPerCohort?4.:5.;
        particleRadiance=nativeSkyIrradianceAt(vec3(voxelFrame.surfaceOrigin.xwy))+.19*voxelFrame.moonRadiance.rgb;
        return;
    }
    if(population>=6u){sprayVertex(candidate-6u*candidatesPerCohort-2u);return;}
    if(rate<=0.0)return;
    vec2 layer=voxelFrame.precipitationOptics.zw;
    bool opticalLayer=layer.y>layer.x;
    if(!opticalLayer) {
        float cloudTop=voxelFrame.precipitationWind.w;
        layer=vec2(min(voxelFrame.precipitationWind.z,cloudTop-35.0),cloudTop);
    }
    bool georeferenced=voxelFrame.options.z!=0u;
    if(georeferenced&&nativeAltitude(voxelFrame.eye.xyz)>layer.y+30.0)return;

    float scale=spacing[band];
    float time=voxelFrame.precipitation.z;
    const float rainDiameters[3]=float[3](1.04,.68,2.34);
    const float snowFallSpeeds[3]=float[3](.86,.57,1.28);
    float centreDiameter=rainDiameters[cohort];
    // Each size cohort has its own downward speed. Rain uses the Atlas
    // terminal-speed fit at its representative droplet diameter.
    float terminalSpeed=snow?snowFallSpeeds[cohort]:9.65-10.3*exp(-.6*centreDiameter);
    const float clockCycle=16384.0;
    int cycleCells=int(round(terminalSpeed*clockCycle/scale));
    terminalSpeed=float(cycleCells)*scale/clockCycle;
    float windCoupling=(snow?.78:.49)*(cohort==1u?1.12:cohort==2u?.83:1.0);
    vec2 wind=voxelFrame.precipitationWind.xy*windCoupling;
    vec2 drift=voxelFrame.precipitationTravel.xy*windCoupling;
    vec3 travel=vec3(drift.x,-terminalSpeed*time,drift.y);
    vec3 gridEye=voxelFrame.eye.xyz-travel;
    uvec3 grid=uvec3(index%16u,(index/256u)%12u,(index/16u)%16u);
    ivec3 cell=ivec3(floor(gridEye/scale))+ivec3(grid)-ivec3(8,6,8);
    // The Y identity completes exactly one lattice cycle when the clock
    // wraps. Moving the camera's sample window never reassigns a seed.
    int cyclicY=((cell.y%cycleCells)+cycleCells)%cycleCells;
    uvec3 key=uvec3(cell.x,cyclicY,cell.z)+uvec3(523u,367u,983u)*(1u+band+3u*population);
    float selection=nativeWeatherVoxelRandom(key+uvec3(2,7,1));
    float intensity=1.0-exp(-rate*(snow?.73:.128));
    float populationGain=1.0;
    if(cohort==1u)populationGain=snow?smoothstep(.70,1.9,rate):smoothstep(2.4,10.5,rate);
    if(cohort==2u)populationGain=snow?smoothstep(2.7,5.3,rate):smoothstep(12.0,26.0,rate);
    // Occupancy has broad shower pockets apart from the per-cell random
    // choice. Elongation along Y follows the falling rain or snow.
    vec3 showerPoint=vec3(cell.x,cyclicY,cell.z)*scale*vec3(.091,.028,.091);
    float shower=nativeWeatherVoxelField(showerPoint,uvec3(53u,13u,73u)).x;
    float admission=min(.985,mix(.11,.99,intensity)*mix(.72,1.28,shower))*populationGain;
    if(selection>=admission)return;
    float emergence=smoothstep(0.0,.075,admission-selection);

    float size=nativeWeatherVoxelRandom(key+uvec3(5,1,3));
    float diameterMm=centreDiameter*mix(.72,1.31,size);
    float phase=nativeWeatherVoxelRandom(key+uvec3(9,2,5));
    vec3 offset=.08+.84*vec3(nativeWeatherVoxelRandom(key+uvec3(0,2,6)),phase,
        nativeWeatherVoxelRandom(key+uvec3(11,5,1)));
    vec3 p=(vec3(cell)+offset)*scale+travel;
    float flakeStyle=nativeWeatherVoxelRandom(key+uvec3(3,4,6));
    // The derivative both displaces the voxels' particles and aligns the
    // streak to their instantaneous velocity. Frequencies close at the
    // same clock cycle as the drop identity.
    vec3 flutterRate=mix(vec3(.83,.72,1.02),vec3(1.64,1.16,1.31),flakeStyle);
    flutterRate=6.2831853*round(flutterRate*clockCycle/6.2831853)/clockCycle;
    vec3 flutterPhase=flutterRate*time+vec3(6.2831853,9.3,8.44)*phase;
    float flutterAmplitude=(snow?mix(.068,.29,size):mix(.013,.048,1.0-size))*
        mix(.73,1.16,clamp(length(wind)/12.0,0.0,1.0));
    vec3 amplitude=flutterAmplitude*vec3(1.0,snow?.33:.15,.79);
    p+=amplitude*sin(flutterPhase);
    vec3 velocity=vec3(wind.x,-terminalSpeed,wind.y)+amplitude*flutterRate*cos(flutterPhase);
    float belowCloud=1.0;
    if(georeferenced) {
        float height=nativeAltitude(p);
        belowCloud=opticalLayer?clamp((layer.y-height)/(layer.y-layer.x),0.0,1.0):
            1.0-smoothstep(layer.x,layer.y,height);
        if(belowCloud<=0.0)return;
    }
    float distanceToEye=length(p-voxelFrame.eye.xyz);
    float cutoff=(1.0-smoothstep(4.00,4.78,distanceToEye/scale))*smoothstep(.24,.78,distanceToEye);
    if(band>0u)cutoff*=smoothstep(3.85,4.75,distanceToEye/spacing[band-1u]);
    if(cutoff<.004)return;
    if(voxelFrame.ocean.spectral.y!=0u&&max(abs(p.x),abs(p.z))<voxelFrame.ocean.region.y&&
       p.y<nativeOceanDatum(p.xz).x)return;

    float shutter=mix(.009,.019,flakeStyle);
    vec3 tail=snow?p:p-velocity*shutter;
    vec4 a=voxelFrame.cameraClip*vec4(p,1),b=voxelFrame.cameraClip*vec4(tail,1);
    if(min(a.w,b.w)<.09)return;

    const vec2 corners[4]=vec2[4](vec2(-1,-1),vec2(1,-1),vec2(-1,1),vec2(1,1));
    vec2 uv=corners[gl_VertexIndex];
    vec2 ndcA=a.xy/a.w,ndcB=b.xy/b.w;
    vec2 limit=1.0+(snow?10.4:2.96)*voxelFrame.metrics.xy;
    if(any(lessThan(max(ndcA,ndcB),-limit))||any(greaterThan(min(ndcA,ndcB),limit)))return;
    vec2 deltaPixels=(ndcA-ndcB)*.5/voxelFrame.metrics.xy;
    float streakPixels=length(deltaPixels);
    vec2 axis=streakPixels>.03?deltaPixels/streakPixels:vec2(0,1);
    // Near-lens streaks retain perspective but do not span the view.
    // The endpoint stays on the drop's world trajectory.
    float maximumStreak=.064/voxelFrame.metrics.y;
    if(streakPixels>maximumStreak) {
        float t=clamp(maximumStreak*a.w/(streakPixels*b.w+maximumStreak*(a.w-b.w)),0.0,1.0);
        b=mix(a,b,t);
    }
    if(snow) {
        // A slowly tumbling flake presents a different projected axis in
        // each wind band. Keep subpixel flakes circular to avoid shimmer.
        float tilt=6.2831853*phase+.66*time*(.58+size);
        axis=vec2(sin(tilt),cos(tilt));
    }
    vec2 normal=vec2(axis.y,-axis.x);
    float projectionScale=length(vec3(voxelFrame.cameraClip[0].y,voxelFrame.cameraClip[1].y,voxelFrame.cameraClip[2].y));
    float pixelScale=projectionScale*.5/(max(.1,a.w)*voxelFrame.metrics.y);
    float radius=snow?mix(.0046,.0165,size*(.65+.35*size))*(cohort==2u?1.29:1.0):.0005*diameterMm;
    float physicalPixels=radius*pixelScale;
    float width=clamp(physicalPixels,snow?.73:.59,snow?5.2:1.48);
    float coverage=min(1.0,physicalPixels/width);
    // A thin streak filters across one dimension. A flake fills an area.
    // This lets unresolved flakes and rain fade into the optical layer.
    float filteredCoverage=snow?coverage*mix(.27,1.0,coverage):coverage;
    float opacity=(snow?.78:.56)*mix(.68,1.18,flakeStyle);
    // The atmosphere has already shaded the background. Distant particle
    // contrast is attenuated by the same extinction without adding airlight again.
    float weatherExtinction=voxelFrame.precipitationOptics.x+voxelFrame.precipitationOptics.y;
    float contrast=exp(-(max(0.0,voxelFrame.atmosphere.x-weatherExtinction)+weatherExtinction*belowCloud)*distanceToEye);
    opacity*=emergence*cutoff*filteredCoverage*belowCloud*contrast;
    vec4 position=uv.y<0.0?b:a;
    float shapeDetail=smoothstep(1.1,3.4,width);
    float tumble=snow?.5+.5*cos(1.15*time+phase*6.2831853):0.0;
    float aspect=snow?mix(1.0,mix(.49,.94,tumble),shapeDetail):1.0;
    position.xy+=position.w*2.0*voxelFrame.metrics.xy*width*(uv.x*normal+uv.y*axis*aspect);
    gl_Position=position;
    particleUv=uv;
    vec3 sky=nativeSkyIrradianceAt(p);
    vec3 sight=(p-voxelFrame.eye.xyz)/max(.01,distanceToEye);
    float solarForward=smoothstep(snow?-.20:.40,.99,dot(sight,voxelFrame.sunDirection.xyz));
    float lunarForward=smoothstep(snow?-.20:.40,.99,dot(sight,voxelFrame.moonDirection.xyz));
    receiverSolar=vec4(p,mix(.034,snow?.19:.42,solarForward));
    vec3 scatter=voxelFrame.moonRadiance.rgb*mix(.030,snow?.17:.33,lunarForward);
    // Snow aggregates return broad diffuse light. Drops show a stronger
    // directional return, especially when viewed toward a brighter sky.
    vec3 ambient=snow?mix(1.19,1.68,flakeStyle)*sky+.15*voxelFrame.horizon.rgb:
        mix(.59,1.09,flakeStyle)*sky+.08*voxelFrame.horizon.rgb;
    particleRadiance=ambient+scatter;
    particleOptics=vec4(min(.93,opacity),float(snow),shapeDetail,flakeStyle);
}
