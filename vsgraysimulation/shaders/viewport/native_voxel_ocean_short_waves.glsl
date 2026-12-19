#ifndef NATIVE_VOXEL_OCEAN_SHORT_WAVES_GLSL
#define NATIVE_VOXEL_OCEAN_SHORT_WAVES_GLSL

uint nativeOceanShortHash(uint bits) {
    bits=(bits^(bits>>16))*2246822519u;
    bits=(bits^(bits>>13))*3266489917u;
    return bits^(bits>>16);
}

// A random tangent plane at each knot. Its value, slope and the quintic
// interpolation agree on both sides of a cell boundary.
vec3 nativeOceanShortKnot(ivec2 cell, vec2 offset, uint seed) {
    uvec2 id=uvec2(cell)&1023u;
    uint key=nativeOceanShortHash(id.x*1597334677u ^ id.y*3812015801u ^ seed);
    vec2 slope=vec2(uvec2(key,key>>10)&1023u)/511.5-1.0;
    float height=(float(key>>20)/4095.0-.5)*.65;
    return vec3(height+dot(slope,offset),slope);
}

vec3 nativeOceanShortNoise(vec2 point,uint seed) {
    ivec2 cell=ivec2(floor(point));
    vec2 t=fract(point);
    vec2 w=t*t*t*(t*(t*6.0-15.0)+10.0);
    vec2 dw=30.0*t*t*(t-1.0)*(t-1.0);
    vec3 a=nativeOceanShortKnot(cell,t,seed);
    vec3 b=nativeOceanShortKnot(cell+ivec2(1,0),t-vec2(1,0),seed);
    vec3 c=nativeOceanShortKnot(cell+ivec2(0,1),t-vec2(0,1),seed);
    vec3 d=nativeOceanShortKnot(cell+ivec2(1,1),t-vec2(1,1),seed);
    vec3 lower=mix(a,b,w.x),upper=mix(c,d,w.x);
    vec3 result=mix(lower,upper,w.y);
    result.yz+=dw*vec2(mix(b.x-a.x,d.x-c.x,w.y),upper.x-lower.x);
    return result;
}

float nativeOceanCapillary(NativeOceanHit hit,vec3 surfaceWind,inout vec3 normal,inout float variance,
                           out float resolvedVariance) {
    resolvedVariance=0.0;
    float speed=surfaceWind.z;
    float breeze=smoothstep(.12,1.9,speed);
    if(breeze<=0.0)return 0.0;
    float rough=smoothstep(7.0,22.0,speed);
    vec4 gain=vec4(smoothstep(1.4,8.2,speed)*mix(.64,1.43,rough),
                   smoothstep(.45,6.8,speed)*mix(.69,1.24,rough),
                   breeze*mix(.35,1.08,smoothstep(1.8,13.0,speed)),
                   breeze*mix(.72,1.52,smoothstep(1.0,15.0,speed)));
    if(hit.underwater)gain.x*=.27;
    vec2 wind=surfaceWind.xy,crosswind=vec2(-wind.y,wind.x);
    vec2 chart=vec2(dot(wind,hit.position.xz),dot(crosswind,hit.position.xz));
    vec2 rayAxis=vec2(dot(wind,hit.projectedFootprint.xy),dot(crosswind,hit.projectedFootprint.xy));
    float pixel=max(hit.projectedFootprint.z,2.5e-7*max(abs(chart.x),abs(chart.y)));
    vec2 footprint=sqrt(vec2(pixel*pixel)+hit.projectedFootprint.w*hit.projectedFootprint.w*rayAxis*rayAxis);
    float distanceWeight=1.0-smoothstep(490.0,1800.0,hit.distance);

    // A whole CPU drift period advances an integral number of cells in
    // both charts, keeping the short waves continuous across clock rebases.
    const vec4 packetMetres=vec4(18.0,4.2,.95,.22);
    const vec4 rmsSlope=vec4(.087,.044,.052,.016);
    const uint seeds[4]=uint[4](1103515245u,374761393u,2798796415u,1597334677u);
    vec2 detail=vec2(0);
    float crest=0.0;
    for(int group=0;group<(hit.underwater?1:4);++group) {
        float slope=rmsSlope[group]*gain[group]*localOptics.w;
        if(slope<=0.0)continue;
        float cell=packetMetres[group]/3.0;
        vec2 inverseSize=vec2(1.0,mix(.85,.64,rough))/cell;
        vec2 projected=footprint*inverseSize;
        float width=length(projected);
        float broad=distanceWeight*(1.0-smoothstep(.17,.84,width));
        float fine=distanceWeight*(1.0-smoothstep(.17,.84,1.414*width));
        // The two charts have independent slopes and different orientations.
        // Transition unresolved slope energy into the reflection lobe.
        float retained=.55*broad*broad+.45*fine*fine;
        resolvedVariance+=slope*slope*retained;
        variance+=slope*slope*(1.0-retained);
        if(broad<=0.0)continue;
        vec2 drift=vec2(NATIVE_OCEAN_FRAME.phases[group+1].z,0);
        vec2 p=(chart-drift)*inverseSize+NATIVE_OCEAN_FRAME.phases[12+group].zw;
        vec3 first=nativeOceanShortNoise(p,seeds[group])*(.742*broad);
        vec2 gradient=first.yz;
        float height=first.x;
        if(fine>0.0) {
            vec2 q=vec2(p.x+p.y,p.y-p.x)+vec2(31.37,17.83);
            vec3 second=nativeOceanShortNoise(q,seeds[group]^2246822519u)*(.474*fine);
            gradient+=vec2(second.y-second.z,second.y+second.z);
            height+=second.x;
        }
        detail+=slope*cell*inverseSize*gradient;
        if(group==0&&speed>5.5&&!hit.underwater)crest+=slope*height*(6.0/cell);
    }
    vec2 localGradient=wind*detail.x+crosswind*detail.y;
    normal=nativeUnit(normal+vec3(-localGradient.x,0,-localGradient.y),normal);
    return crest;
}
#endif
