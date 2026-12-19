#ifndef NATIVE_VOXEL_WATER_EXCHANGE_GLSL
#define NATIVE_VOXEL_WATER_EXCHANGE_GLSL

// Directional, dispersive carrier waves under a slow packet envelope. Use
// angular frequencies already wrapped by the host, including the current.
// Keep subpixel energy in the reflection lobe rather than in glint pixels.
void nativeWaterCrossSea(NativeOceanHit hit,vec3 wind,inout vec3 normal,
                         inout float variance,inout float resolved) {
    float gain=localOptics.w*smoothstep(.6,9.,wind.z);
    if(gain<.001||hit.underwater)return;
    vec2 axis=wind.xy,across=vec2(-axis.y,axis.x);
    vec2 p=vec2(dot(hit.position.xz,axis),dot(hit.position.xz,across));
    vec2 slope=vec2(0);
    const ivec4 phaseIndex=ivec4(2,4,5,6);
    const vec4 k=vec4(1.0833078,3.8079911,8.490791,24.1661);
    const vec4 strength=vec4(.059,.062,.049,.031);
    const vec4 turn=vec4(-.63,.37,-.32,.82);
    vec2 phase=localFlow.zw;
    vec2 bend=sin(mat2(.32,-.14,.25,.37)*p+phase);
    vec2 warp=sin(mat2(.79,.42,-.88,.51)*p+bend*1.37-phase.yx);
    for(int i=0;i<4;++i) {
        vec2 d=normalize(vec2(1.,turn[i]));
        float width=k[i]*nativeOceanWaveFootprint(hit.projectedFootprint,axis*d.x+across*d.y);
        float weight=1.-smoothstep(.55,2.5,width);
        float amplitude=gain*strength[i];
        variance+=.5*amplitude*amplitude*(1.-weight*weight);
        resolved+=.5*amplitude*amplitude*weight*weight;
        if(weight<=0.)continue;
        float carrier=dot(p,d)*k[i]+NATIVE_OCEAN_FRAME.phases[phaseIndex[i]].y;
        float modulation=dot(bend,d)*1.31+dot(warp,d.yx)*(.5+.45*float(i));
        slope+=d*(weight*amplitude*sin(carrier+modulation)*(.78+.29*dot(warp,d)));
    }
    // Crosswind swell persists after the short carriers have passed
    // below the pixel footprint. Transfer its lost variance to the BRDF.
    vec2 packet=sin(mat2(.034,-.018,.026,.041)*p+phase);
    for(int i=0;i<2;++i) {
        vec2 d=i==0?vec2(.8,.6):vec2(.96,-.28);
        float wavenumber=6.2831853/(i==0?23.:46.);
        float width=wavenumber*nativeOceanWaveFootprint(hit.projectedFootprint,axis*d.x+across*d.y);
        float weight=1.-smoothstep(.55,2.5,width);
        float amplitude=gain*(i==0?.036:.026);
        float power=.5*amplitude*amplitude;
        variance+=power*(1.-weight*weight);
        resolved+=power*weight*weight;
        float carrier=dot(p,d)*wavenumber+NATIVE_OCEAN_FRAME.phases[10+i].y;
        slope+=d*(weight*amplitude*sin(carrier+.95*dot(packet,d.yx)));
    }
    vec2 gradient=slope.x*axis+slope.y*across;
    normal=nativeUnit(normal-vec3(gradient.x,0.,gradient.y),normal);
}

// Resolve the residual slope of short impact packets too small for the
// near wake atlas. The same envelope and wave number feed both paths.
// This adds no second displacement and does not alter the collision datum.
void nativeWaterContactRipples(NativeOceanHit hit,inout vec3 normal,inout float bubbles) {
    if(voxelFrame.oceanDisturbance.counts.x==0u||hit.distance>95.||hit.footprint>.42)return;
    vec2 slope=vec2(0);
    float fade=(1.-smoothstep(55.,95.,hit.distance))*(1.-smoothstep(.08,.42,hit.footprint));
    float pitch=2./(NATIVE_OCEAN_FRAME.wakeNear.z*float(textureSize(wakeFoamField,0).x));
    for(uint i=0u;i<voxelFrame.oceanDisturbance.counts.x;++i) {
        vec4 ring=voxelFrame.oceanDisturbance.packets[i];
        vec2 shape=voxelFrame.oceanDisturbance.waveShape[i].xy;
        vec2 delta=hit.position.xz-ring.xy;
        float d=sqrt(dot(delta,delta)+.04*shape.x*shape.x);
        float offset=d-ring.z;
        float span=3.*shape.x;
        if(abs(offset)>=span)continue;
        float edge=1.-offset*offset/(span*span);
        float phase=shape.y*offset;
        float energy=fade*ring.w*edge*edge*(1.-smoothstep(.6,2.9,shape.y*hit.footprint));
        float gradient=-6.*offset/(span*span)*cos(phase)-shape.y*edge*sin(phase);
        float lost=smoothstep(.65,2.9,shape.y*pitch);
        // The smaller trailing rings disperse behind the main front.
        float trail=smoothstep(0.,.8,-offset/shape.x)*(1.-smoothstep(.32,1.3,shape.y*hit.footprint));
        slope+=delta/d*energy*(lost*gradient+.46*trail*shape.y*sin(phase*3.1));
        bubbles+=energy*shape.y*edge*smoothstep(.12,1.,cos(phase))*.38;
    }
    normal=nativeUnit(normal-vec3(slope.x,0.,slope.y),normal);
}

// A true 3D distance test on reconstructed opaque samples. A distant cliff,
// sky or a deck above the interface must not paint a white screen-space halo.
// Used only when the water ray could contact a bank or exposed reef.
float nativeWaterContact(NativeOceanHit hit,float depth) {
    if(hit.distance>230.||hit.footprint>.55||depth>3.)return 0.;
    vec4 clip=voxelFrame.cameraClip*vec4(hit.position,1.);
    ivec2 size=textureSize(sceneDepth,0);
    vec2 center=(clip.xy/clip.w*.5+.5)*vec2(size);
    float pixel=max(.003,hit.projectedFootprint.z);
    float nearBank=0.;
    const vec2 offsets[8]=vec2[8](vec2(.31,0),vec2(-.31,0),vec2(0,.31),vec2(0,-.31),
        vec2(.53,.53),vec2(.53,-.53),vec2(-.53,.53),vec2(-.53,-.53));
    for(int i=0;i<8;++i) {
        ivec2 at=ivec2(floor(center+offsets[i]/pixel));
        if(any(lessThan(at,ivec2(0)))||any(greaterThanEqual(at,size)))continue;
        float z=texelFetch(sceneDepth,at,0).r;
        if(z<=0.)continue;
        vec3 point=nativeOceanDepthPoint(at,z,size);
        vec3 delta=point-hit.position;
        float contact=1.-smoothstep(.22,1.45,dot(delta,delta));
        nearBank+=contact*smoothstep(-.24,.03,delta.y)*(1.-smoothstep(.32,.83,delta.y));
    }
    return smoothstep(.035,1.9,nearBank)*(1.-smoothstep(.12,.55,hit.footprint));
}

// Depth-limited breaking, followed by two advected samples of older crests.
// Neither the shoreline nor a constant depth contour emits foam on its own.
vec2 nativeWaterRunup(NativeOceanHit hit,float depth,float elevation,float wind) {
    if(hit.footprint>.65||hit.distance>350.)return vec2(0);
    float bank=nativeWaterContact(hit,depth);
    float rms=max(.001,sqrt(hit.foamHistory.z));
    float bed=depth<0.?0.:1.-smoothstep(.08,.84,depth);
    float influence=max(bed,bank);
    if(influence<.001)return vec2(0);
    float steep=smoothstep(.002,.063,hit.crestCompression);
    float overturn=smoothstep(.06,.46,elevation/max(.12,depth));
    float front=smoothstep(-.2,1.2,hit.crest/rms);
    vec2 trail=smoothstep(vec2(.0,.32),vec2(1.45,1.86),hit.foamHistory.xy/rms);
    float force=clamp(.35*steep+.44*overturn+.31*front,0.,1.);
    float activity=smoothstep(.0001,.003,rms)*(.39+.61*smoothstep(1.5,9.,wind));
    float spray=influence*activity*max(force,dot(trail,vec2(.52,.29)));
    vec2 axis=NATIVE_OCEAN_FRAME.wind.xy;
    vec2 p=vec2(dot(hit.position.xz,axis),dot(hit.position.xz,vec2(-axis.y,axis.x)));
    vec2 chart=p*vec2(.12,.24)-NATIVE_OCEAN_FRAME.foamPattern.xy;
    vec2 shift=sin(localFlow.zw+chart*vec2(3.14159265,6.28318531))*.11;
    vec2 cell=chart*4.+shift+hit.normal.xz*.48;
    float band=nativeOceanNoise(cell);
    float film=nativeOceanNoise(mat2(4.,-2.,2.,3.)*cell+1.1*band);
    float grain=1.-smoothstep(.03,.24,hit.footprint);
    float pores=mix(.5,nativeOceanNoise(mat2(9.,11.,-14.,9.)*cell+film*2.6),grain);
    float lace=smoothstep(.26,.76,.33*band+.39*film+.28*pores+.12*force);
    float cover=1.-smoothstep(.21,.65,hit.footprint);
    return clamp(vec2(spray*lace*.97,activity*influence*(.39*force+.55*trail.x+.24*trail.y)*(.45+.55*band))*cover,0.,1.);
}
#endif
