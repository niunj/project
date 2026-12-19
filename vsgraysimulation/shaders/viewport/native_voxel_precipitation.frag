#version 450
#extension GL_GOOGLE_include_directive : require
#include "native_voxel.glsl"
#include "native_voxel_cloud_column.glsl"

layout(set=2,binding=0) uniform sampler3D airVolume;
layout(set=2,binding=1) uniform sampler2D opaqueDepth;
layout(location=0) in vec2 particleUv;
layout(location=1) in vec3 particleRadiance;
layout(location=2) flat in vec4 particleOptics;
layout(location=3) flat in vec4 receiverSolar;
layout(location=0) out vec4 linearColor;

// Twenty vertical slices, 0.2 m apart. Each slice is filtered independently
// to avoid interpolation across unrelated rows of the flattened atlas.
layout(set=2,binding=2) uniform sampler2D breakerVolume;
vec4 sampleRoller(vec3 p) {
    vec3 q=vec3(2.*p.xz,5.*p.y+3.);
    if(any(lessThan(q,vec3(0)))||any(greaterThan(q,vec3(319,319,19))))return vec4(0,0,1,1);
    int a=int(q.z),b=min(19,a+1);
    vec2 uv=(q.xy+.5)/320.;
    vec2 grid=vec2(.2,.25);
    return mix(textureLod(breakerVolume,(vec2(a%5,a/5)+uv)*grid,0.),
               textureLod(breakerVolume,(vec2(b%5,b/5)+uv)*grid,0.),fract(q.z));
}
vec3 rollerNormal(vec3 p) {
    const vec3 X=vec3(.22,0,0),Y=vec3(0,.1,0),Z=vec3(0,0,.22);
    vec3 grad=vec3(sampleRoller(p-X).x-sampleRoller(p+X).x,
        2.2*(sampleRoller(p-Y).x-sampleRoller(p+Y).x),sampleRoller(p-Z).x-sampleRoller(p+Z).x);
    return normalize(grad+vec3(0,.004,0));
}
// Continuous world-space turbulence breaks up the skin below the volume
// pitch. It only modulates existing liquid, never creates isolated droplets.
float rollerNoise(vec3 pos) {
    vec3 c=floor(pos),f=fract(pos);
    f=f*f*(3.-2.*f);
    vec4 k=vec4(0,1,113,114)+dot(c,vec3(1,113,53));
    vec4 n=mix(fract(sin(k)*43758.546),fract(sin(k+53.)*43758.546),f.z);
    vec2 h=mix(n.xz,n.yw,f.x);
    return mix(h.x,h.y,f.y);
}
vec4 integrateRoller(float depth) {
    vec2 ndc=2.*gl_FragCoord.xy*voxelFrame.metrics.xy-1.;
    vec4 nearH=voxelFrame.inverseClip*vec4(ndc,1.,1.);
    vec3 eye=voxelFrame.eye.xyz;
    vec3 ray=normalize(nearH.xyz-eye*nearH.w);
    if(depth>0.) {
        vec4 hit=voxelFrame.inverseClip*vec4(ndc,depth,1.);
        ray=normalize(hit.xyz-eye*hit.w);
    }
    vec3 o=eye-voxelFrame.surfaceOrigin.xwy;
    vec2 slope=voxelFrame.ocean.phases[0].zw;
    o.y-=dot(eye.xz,slope);
    vec3 d=ray;
    d.y-=dot(ray.xz,slope);
    vec3 inv=1./mix(d,vec3(1.e-7),lessThan(abs(d),vec3(1.e-7)));
    vec3 a=(vec3(0,-.6,0)-o)*inv,b=(vec3(159.5,3.2,159.5)-o)*inv;
    vec3 lo=min(a,b),hi=max(a,b);
    float start=max(0.,max(lo.x,max(lo.y,lo.z)));
    float end=min(500.,min(hi.x,min(hi.y,hi.z)));
    if(depth>0.) {
        vec4 hit=voxelFrame.inverseClip*vec4(ndc,depth,1.);
        if(hit.w>0.)end=min(end,length(hit.xyz/hit.w-eye));
    }
    if(start>=end)discard;
    float ds=max(.17,(end-start)/144.);
    vec3 sun=voxelFrame.sunDirection.xyz;
    float forward=pow(max(dot(ray,sun),0.),6.);
    vec3 sum=vec3(0);
    vec3 drift=vec3(.24,.82,.16)*voxelFrame.surfaceOrigin.z;
    float trans=1.;
    vec3 direct=vec3(0);
    bool lit=false;
    for(int k=0;k<144;k++) {
        float t=start+(float(k)+.5)*ds;
        if(t>=end||trans<.012)break;
        vec3 pos=o+d*t;
        vec4 field=sampleRoller(pos);
        if(field.x+field.y<.004)continue;
        if(!lit) {
            vec2 col=nativeRegionalCloudColumn(eye+ray*t);
            direct=mix(voxelFrame.sunRadiance.rgb,voxelFrame.cloudSun.rgb*col.x,col.y);
            lit=true;
        }
        // Smooth density isosurface, with a less dense entrained mist phase.
        vec3 world=pos+vec3(voxelFrame.surfaceOrigin.x,0,voxelFrame.surfaceOrigin.y);
        vec3 uvw=(world-drift)*vec3(3.3,5.2,3.3);
        float eddy=rollerNoise(uvw)+.55*rollerNoise(uvw*2.71)-.775;
        float liquid=smoothstep(.076,.29,field.x*max(.12,1.+1.68*eddy));
        float extinction=liquid*4.8+field.y*(.74+.72*eddy);
        float opacity=1.-exp(-extinction*ds);
        float illum=.17+.17*forward;
        vec3 scatter=vec3(.91,.96,1.);
        if(liquid>.005) {
            vec3 n=rollerNormal(pos);
            n=normalize(n+.26*vec3(eddy,-eddy,.45*eddy));
            float nl=clamp(.42+.58*dot(n,sun),0.,1.);
            float spec=pow(max(dot(reflect(ray,n),sun),0.),36.);
            illum=mix(illum,.055+.27*nl+.15*spec,liquid);
            // The underside transmits some of the water colour. Aerated
            // impact cores stay near-neutral under the same illuminant.
            float film=liquid*(1.-smoothstep(.13,.44,field.x));
            scatter=mix(scatter,vec3(.50,.78,.85),film*(1.-.48*nl));
        }
        vec3 light=particleRadiance*(.35+.54*field.w)+direct*illum*(.20+.80*field.z);
        sum+=trans*opacity*light*scatter*(1.+.37*eddy);
        trans*=1.-opacity;
    }
    if(trans>.999)discard;
    return vec4(sum,1.-trans);
}
void main() {
    float surface=texelFetch(opaqueDepth,ivec2(gl_FragCoord.xy),0).r;
    if(particleOptics.y>4.5) {
        vec2 uv=gl_FragCoord.xy*voxelFrame.metrics.xy;
        float d=voxelFrame.mediumProfile.y;
        if(surface>0.) {
            vec4 hit=voxelFrame.inverseClip*vec4(2.*uv-1.,surface,1.);
            d=min(d,length(hit.xyz/hit.w-voxelFrame.eye.xyz));
        }
        float z=sqrt(d/voxelFrame.mediumProfile.y);
        float count=float(textureSize(airVolume,0).z);
        vec4 air=textureLod(airVolume,vec3(uv,(z*(count-1.)+.5)/count),0.);
        linearColor=vec4(air.rgb,1.-air.a);
        return;
    }
    if(particleOptics.y>3.5){linearColor=integrateRoller(surface);return;}
    if(gl_FragCoord.z<=surface)discard;
    bool snow=particleOptics.y>.5;
    float profile;
    if(snow) {
        float radiusSquared=dot(particleUv,particleUv);
        float aggregate=radiusSquared;
        if(particleOptics.z>.04) {
            float x=particleUv.x,y=particleUv.y;
            float x2=x*x,y2=y*y;
            float lobes=x*(x2-3.0*y2);
            float branches=(x2-y2)*(x2*x2-14.0*x2*y2+y2*y2);
            aggregate+=particleOptics.z*(mix(-.38,.43,particleOptics.w)*lobes+
                mix(.03,.28,particleOptics.w)*branches+.15*x*y);
        }
        profile=1.0-smoothstep(.055,mix(.94,.78,particleOptics.z),aggregate);
        // Porous aggregates show a softer interior and irregular arms.
        // Subpixel flakes stay circular and only integrate their coverage.
        float core=1.0-smoothstep(.08,.61,radiusSquared);
        float ice=sin(7.2*particleUv.x+3.1*particleUv.y+6.2831853*particleOptics.w);
        profile*=mix(1.0,.81+.16*core+.07*ice,particleOptics.z);
    } else {
        float width=mix(.40,.84,smoothstep(-.91,.81,particleUv.y));
        float crossSection=1.0-smoothstep(.03,width,abs(particleUv.x));
        float ends=smoothstep(-1.0,-.24,particleUv.y)*(1.0-smoothstep(.64,1.0,particleUv.y));
        float head=mix(.66,1.0,smoothstep(-.52,.48,particleUv.y));
        profile=crossSection*ends*head;
    }
    float opacity=particleOptics.x*profile;
    if(opacity<=.0005)discard;
    if(surface>0.0) {
        vec2 ndc=2.0*gl_FragCoord.xy*voxelFrame.metrics.xy-1.0;
        float backgroundReciprocalW=(voxelFrame.inverseClip*vec4(ndc,surface,1)).w;
        if(backgroundReciprocalW>1.e-7) {
            float clearance=1.0/backgroundReciprocalW-1.0/gl_FragCoord.w;
            opacity*=smoothstep(0.0,snow?.14:.09,clearance);
        }
    }
    // Evaluate only visible drops. Use the same sun-space column as
    // the ground and water, never attenuate the regional mean twice.
    vec2 column=nativeRegionalCloudColumn(receiverSolar.xyz);
    vec3 direct=mix(voxelFrame.sunRadiance.rgb,voxelFrame.cloudSun.rgb*column.x,column.y);
    linearColor=vec4((particleRadiance+receiverSolar.w*direct)*opacity,opacity);
}
