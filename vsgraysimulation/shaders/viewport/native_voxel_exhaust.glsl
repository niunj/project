#ifndef NATIVE_EXHAUST_GLSL
#define NATIVE_EXHAUST_GLSL
#extension GL_EXT_control_flow_attributes : enable
#ifndef EXHAUST_RESPONSE_WEIGHT
#define EXHAUST_RESPONSE_WEIGHT(i) 1.0
#endif
struct OpticalExhaust { vec4 nozzleRadius; vec4 axisLength; vec4 thermal; vec4 extinction; };
// Grey-gas LTE engineering approximation, not a measured engine line spectrum.
vec3 exhaustPlanck(float temperature,vec3 lower,vec3 upper) {
    vec3 sum=vec3(0),step=(upper-lower)/6.0;
    [[dont_unroll]] for(int i=0;i<6;++i) {
        vec3 wavelength=(lower+(float(i)+.5)*step)*1.e-6;
        vec3 exponent=vec3(.01438776877)/(wavelength*temperature);
        sum+=EXHAUST_RESPONSE_WEIGHT(i)*vec3(1.191042972e-16)/(pow(wavelength,vec3(5))*(exp(min(exponent,vec3(80)))-1.0))*step*1.e-6;
    }
    return sum;
}
float opticalSmokeNoise(vec3 p) {
    vec3 i=floor(p),u=fract(p);u=u*u*(3.0-2.0*u);
    float result=0.0;
    [[dont_unroll]] for(int k=0;k<8;++k) {
        vec3 corner=vec3(k&1,(k>>1)&1,(k>>2)&1);
        vec3 weight=mix(1.0-u,u,corner);
        float n=fract(sin(dot(i+corner,vec3(127.1,311.7,74.7)))*43758.5453);
        result+=n*weight.x*weight.y*weight.z;
    }
    return result;
}
vec4 integrateOpticalMedium(OpticalExhaust jet,vec3 eye,vec3 ray,float maximumRange,vec3 lower,vec3 upper,float extinction,vec3 scatteredLight) {
    float lengthM=jet.axisLength.w,radiusM=jet.nozzleRadius.w;
    bool smoke=jet.thermal.w<0.0;
    bool fire=jet.thermal.w==0.0;
    vec3 axis=jet.axisLength.xyz;
    vec3 centre=jet.nozzleRadius.xyz+axis*(lengthM*.5);
    float bound=lengthM*.5+radiusM*((smoke||fire)?2.5:1.5);
    vec3 offset=eye-centre;float b=dot(offset,ray),disc=b*b-dot(offset,offset)+bound*bound;
    if(disc<=0.0||extinction<=0.0)return vec4(0);
    float first=max(0.0,-b-sqrt(disc)),last=min(maximumRange,-b+sqrt(disc));
    // Tight cylinder/slab clipping prevents a long thin trail being skipped by
    // fixed ray samples at a side-on view.
    vec3 base=eye-jet.nozzleRadius.xyz;
    float axial=dot(base,axis),axialRay=dot(ray,axis);
    if(abs(axialRay)>1.e-7) {
        float a=-axial/axialRay,c=(lengthM-axial)/axialRay;
        first=max(first,min(a,c));last=min(last,max(a,c));
    } else if(axial<0.0||axial>lengthM)return vec4(0);
    vec3 sideRay=ray-axis*axialRay,sideBase=base-axis*axial;
    float aa=dot(sideRay,sideRay),bb=dot(sideRay,sideBase);
    float rr=radiusM*((smoke||fire)?2.5:1.55),cc=dot(sideBase,sideBase)-rr*rr;
    if(aa>1.e-8) {
        float dd=bb*bb-aa*cc;if(dd<=0.0)return vec4(0);
        first=max(first,(-bb-sqrt(dd))/aa);last=min(last,(-bb+sqrt(dd))/aa);
    } else if(cc>0.0)return vec4(0);
    if(last<=first)return vec4(0);
    vec3 tangent=normalize(cross(axis,abs(axis.y)<.8?vec3(0,1,0):vec3(1,0,0)));
    vec3 crossAxis=cross(axis,tangent);
    int samples=32;
#ifdef DISPLAY_ADVECTED_WISPS
    bool advected=smoke && jet.extinction.w==1.0;
    if(advected)samples=20;
#endif
    float step=(last-first)/float(samples),transmission=1.0;vec3 emission=vec3(0);
    // Approximate aerosol scattering roll-off with wavelength. Extinction is
    // split into scattering and absorption, so emission is absorption-weighted.
    vec3 albedo=smoke?clamp(-jet.thermal.w,0.0,1.0)*
        clamp(pow(vec3(.55)/((lower+upper)*.5),vec3(1.3)),vec3(0),vec3(1)):vec3(0);
    [[dont_unroll]] for(int i=0;i<samples;++i) {
        vec3 p=eye+ray*(first+(float(i)+.5)*step)-jet.nozzleRadius.xyz;
        float along=dot(p,axis),u=along/lengthM;
        if(u<=0.0||u>=1.0)continue;
        float time=jet.thermal.z;
        float wobble=.035*radiusM*u;
        vec2 radial=vec2(dot(p,tangent),dot(p,crossAxis))-
            wobble*vec2(sin(along*7.0-time*19.0),cos(along*9.0-time*23.0));
        float radius=radiusM*(1.0+.45*u);
        float density=exp(-3.0*dot(radial,radial)/(radius*radius))*(1.0-smoothstep(.35,1.0,u));
        // Stationary pressure cells with small scene-time fluctuations, plus advected mixing.
        float shock=.78+.22*pow(.5+.5*cos(along/max(.1,radiusM)*6.0),3.0);
        float mixing=.95+.05*sin(12.0*along-time*jet.thermal.w*.15);
        float temperature=mix(jet.thermal.y,jet.thermal.x,exp(-.55*u)*mixing);
        if(smoke||fire) {
            vec3 q=(p-axis*(time*(fire?3.0:.7)))/max(.35,radiusM);
#ifdef DISPLAY_ADVECTED_WISPS
            if(advected) {
                // Material coordinates follow the emitted packet across segment boundaries.
                float birth=time-mix(jet.extinction.y,jet.extinction.z,u);
                float age=mix(jet.extinction.y,jet.extinction.z,u);
                float scale=.17+.58*age;
                float phase=13.0*birth+.9*sin(7.1*birth);
                vec2 roll=vec2(sin(phase),cos(.82*phase))+.32*vec2(cos(2.2*phase),sin(1.7*phase));
                radial-=scale*(.16+.34*smoothstep(0.0,.65,age))*roll;
                q=vec3(radial/scale*.83,birth*17.0);
                q.xy+=.45*vec2(sin(q.z*.78),cos(q.z*.59));
            }
#endif
            float noise=.6*opticalSmokeNoise(q*1.7)+.28*opticalSmokeNoise(q*3.7)+.12*opticalSmokeNoise(q*8.1);
            radius=radiusM*(.7+1.0*u)*(1.0+.35*(noise-.5));
            density=exp(-2.4*dot(radial,radial)/(radius*radius))*smoothstep(0.0,.08,u)*(1.0-smoothstep(.65,1.0,u));
#ifdef DISPLAY_ADVECTED_WISPS
            if(advected) {
                radius=radiusM*(.55+1.1*noise);
                float envelope=smoothstep(0.0,.14,u)*(1.0-smoothstep(.86,1.0,u));
                density=envelope*exp(-2.2*dot(radial,radial)/(radius*radius))*smoothstep(.23,.70,noise);
            }
#endif
            density*=smoothstep(.16,.66,noise);
            shock=1.0;
            temperature=mix(jet.thermal.y,jet.thermal.x,exp(-1.3*u));
            if(fire)temperature=mix(jet.thermal.y,jet.thermal.x,exp(-.65*u)*(.78+.22*noise));
        }
        float opacity=1.0-exp(-extinction*density*shock*step);
        vec3 source=scatteredLight*(albedo/.08);
#ifdef DISPLAY_ADVECTED_WISPS
        // Cold display mist only scatters visible light.
        if(!advected)
#endif
        source+=(vec3(1)-albedo)*exhaustPlanck(temperature,lower,upper);
        emission+=transmission*opacity*source;
        transmission*=1.0-opacity;
    }
    return vec4(emission,1.0-transmission);
}
vec4 integrateExhaust(OpticalExhaust jet,vec3 eye,vec3 ray,float maximumRange,vec3 lower,vec3 upper,float extinction) {
    return integrateOpticalMedium(jet,eye,ray,maximumRange,lower,upper,extinction,vec3(0));
}
#endif
