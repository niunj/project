#ifndef NATIVE_VOXEL_WATER_OPTICS_GLSL
#define NATIVE_VOXEL_WATER_OPTICS_GLSL

// Highest-priority layer wins, matching the CPU landscape sampler. These
// layers partition existing water. They never invent new basins or levels.
vec4 localOptics,localFlow;
void resolveWaterZone(vec2 p) {
    localOptics=vec4(0);
    localFlow=vec4(0);
    float remaining=1.;
    vec2 phaseSin=vec2(0),phaseCos=vec2(0);
    for(uint at=0u;at<voxelFrame.waterCounts.x;) {
        vec4 desc=voxelFrame.waterZones[at];
        uint n=uint(desc.x),first=at+3u;
        bool river=desc.y>.5,inside=false;
        float gap=1.e30,blendWidth=6.;
        vec2 velocity=vec2(0);
        vec4 a=voxelFrame.waterZones[first+(river?0u:n-1u)];
        for(uint j=river?1u:0u;j<n;++j) {
            vec4 b=voxelFrame.waterZones[first+j];
            vec2 d=b.xy-a.xy;
            float u=clamp(dot(p-a.xy,d)/max(1.e-8,dot(d,d)),0.,1.);
            float width=mix(a.z,b.z,u);
            float dist=length(p-a.xy-u*d)-(river?.5*width:0.);
            if(dist<gap) {
                gap=dist;
                if(river) {
                    blendWidth=clamp(.36*width,.1,6.);
                    velocity=d*mix(a.w,b.w,u)/max(length(d),1.e-5);
                }
            }
            if(!river&&(a.y>p.y)!=(b.y>p.y)&&p.x<a.x+(p.y-a.y)*d.x/d.y)inside=!inside;
            a=b;
        }
        if(river)inside=gap<=0.;
        if(inside) {
            // Work inward from each boundary. Let lower priority water
            // contribute only in the mixing strip, never outside its mask.
            float weight=remaining*smoothstep(0.,blendWidth,abs(gap));
            vec4 flow=voxelFrame.waterZones[at+2u];
            if(river&&desc.z<.5) {
                flow.xy=velocity;
                flow.zw=voxelFrame.surfaceOrigin.z*(vec2(1.18,1.93)+min(12.,length(velocity))*vec2(3.9,8.7));
            }
            localOptics+=weight*voxelFrame.waterZones[at+1u];
            localFlow.xy+=weight*flow.xy;
            // Phase lives on a circle. Interpolating wrapped angles
            // directly causes the whole mixing strip to flash.
            phaseSin+=weight*sin(flow.zw);phaseCos+=weight*cos(flow.zw);
            remaining-=weight;
            if(remaining<.0001)break;
        }
        at=first+n;
    }
    localOptics+=remaining*voxelFrame.waterResponse;
    localFlow.xy+=remaining*voxelFrame.flowResponse.xy;
    localFlow.zw=voxelFrame.flowResponse.zw;
    if(remaining<1.)localFlow.zw=atan(phaseSin+remaining*sin(localFlow.zw),phaseCos+remaining*cos(localFlow.zw)+1.e-6);
}

// Split additional extinction between absorption and scattering. The sum
// must also be used by submerged camera paths.
vec3 nativeWaterParticles() {
    return localOptics.x*vec3(.89,1.,1.13);
}
vec3 nativeWaterAbsorption() {
    return max(NATIVE_OCEAN_FRAME.absorption.rgb,vec3(0))+.23*nativeWaterParticles();
}
vec3 nativeWaterScattering() {
    return max(NATIVE_OCEAN_FRAME.scattering.rgb,vec3(0))+.77*nativeWaterParticles();
}

// Finite-band approximation to converging refracted rays. The footprint
// fades to unit gain, so a distant floor does not sparkle. Modulate only
// the directly illuminated share, with a zero-mean pattern.
float nativeWaterFocus(NativeOceanHit hit,vec3 solar,vec3 sky,float depth,float confidence) {
    float gain=localOptics.z*confidence*smoothstep(.04,.38,depth)*
        (1.-smoothstep(2.5,7.,depth))*(1.-smoothstep(.04,.26,hit.footprint));
    if(gain<.001)return 1.;
    vec3 fraction=solar/max(vec3(.0001),solar+nativeOceanPi*sky);
    float lit=dot(fraction,vec3(.2126,.7152,.0722));
    vec2 q=hit.position.xz+hit.normal.xz*min(1.4,depth)*.6;
    vec2 phase=localFlow.zw;
    vec2 warp=sin(mat2(2.1,1.7,-1.6,2.3)*q-phase);
    vec2 bands=sin(mat2(9.,-4.,5.,8.)*q+phase.yx+1.32*warp);
    float focus=bands.x*bands.y+.28*(bands.x+bands.y);
    return 1.+.39*gain*lit*focus;
}

// Short current ripples are visual normals, never an extra displacement.
// At distance, move unresolved slope energy into the specular roughness.
void nativeCurrentDetail(NativeOceanHit hit,inout vec3 normal,inout float variance) {
    vec2 velocity=localFlow.xy;
    float speed=length(velocity);
    if(speed<.015)return;
    vec2 flow=velocity/speed,across=vec2(-flow.y,flow.x);
    vec2 p=vec2(dot(hit.position.xz,flow),dot(hit.position.xz,across));
    // Stretched shear bands travel downstream. Carrier phase includes the
    // Doppler term k_parallel * U. Use periodic inputs on long timelines.
    vec2 phase=localFlow.zw;
    vec2 ripple=p.x*vec2(3.9,8.7)-phase;
    vec2 distortion=sin(vec2(.73,1.7)*p.y+vec2(.24,-.35)*p.x+sin(ripple.yx)*.26);
    vec2 waves=sin(ripple+p.y*vec2(1.2,-2.7)+1.7*distortion);
    float visible=1.-smoothstep(.05,.36,hit.footprint);
    float slope=.078*smoothstep(.015,1.55,speed);
    float shear=.65+.35*sin(p.y*2.86+distortion.x+.28*sin(ripple.x));
    variance+=slope*slope*(1.-visible*visible)*.58;
    vec2 gradient=slope*visible*shear*(flow*dot(waves,vec2(.79,.50))+across*(waves.x-waves.y)*.35);
    normal=nativeUnit(normal-vec3(gradient.x,0.,gradient.y),normal);
}
#endif
