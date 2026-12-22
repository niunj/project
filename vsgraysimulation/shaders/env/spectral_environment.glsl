// Optional aperture-domain environment transport. No exposure, gain, noise or
// cosmetic texture belongs here. Geometry and cloud density remain authoritative.
float spectralHeight(vec3 pos,vec3 dir,float t) {
    // Stable local spherical approximation (avoid subtracting 6e6 float radii).
    return max(0.,pos.y+dir.y*t+(1.-dir.y*dir.y)*t*t/(2.*6371000.));
}
float spectralTemperature(float height) {
    if(bb.irHeader.x>.5)return max(193.,bb.irHeader.z-.0065*clamp(height+bb.irHeader.y,0.,11000.));
    return clamp(bb.spectralAir.x-bb.spectralAir.y*height,210.,330.);
}
float spectralAirExtinction(float height) {
    return bb.spectralAir.z*exp(-height/bb.spectralAir.w);
}
// Six heights, eight log-range knots. Evaluate the extinction for the WHOLE
// path, not the integration step, or saturated lines will be counted again
// at every cloud/air subdivision. vec2 is extinction/m and LTE source ratio.
vec2 columnEntry(int h,int r) {
    vec4 pair=bb.irTable[4*h+(r>>1)];
    return (r&1)==0?pair.xy:pair.zw;
}
vec2 columnOptics(float localHeight,float rangeM) {
    float h=max(0.,localHeight+bb.irHeader.y);
    float layer=h<500.?h/500.:h<1500.?1.+(h-500.)/1000.:
                h<3000.?2.+(h-1500.)/1500.:h<8000.?3.+(h-3000.)/5000.:
                min(5.,4.+(h-8000.)/7000.);
    float r=clamp(log2(max(rangeM,15.625)/15.625)*.5,0.,7.);
    int i=min(6,int(r)),j=min(4,int(layer));
    vec2 a=mix(columnEntry(j,i),columnEntry(j+1,i),layer-float(j));
    vec2 b=mix(columnEntry(j,i+1),columnEntry(j+1,i+1),layer-float(j));
    vec2 v=mix(a,b,r-float(i));
    if(a.x>0.&&b.x>0.)v.x=a.x*pow(b.x/a.x,r-float(i));
    return vec2(v.x/clamp(rangeM,15.625,256000.),v.y);
}
vec2 airOptics(float h,float rangeM) {
    if(bb.irHeader.x>.5)return columnOptics(h,rangeM);
    return vec2(spectralAirExtinction(h),1.);
}
void spectralAccumulate(float opticalDepth,float source,inout float trans,inout float radiance) {
    float absorbed=1.-exp(-max(0.,opticalDepth));
    radiance+=trans*absorbed*source;trans*=1.-absorbed;
}
void spectralAirSegment(vec3 pos,vec3 dir,float start,float end,float rangeM,inout float trans,inout float radiance) {
    if(end<=start)return;
    if(end-start<2000.) {
        float h=spectralHeight(pos,dir,(start+end)*.5);
        vec2 a=airOptics(h,rangeM);
        spectralAccumulate(a.x*(end-start),
            bb.band.w>=1.5?a.y*bandExitance(spectralTemperature(h))/PI:skyMapL(dir),trans,radiance);return;
    }
    [[dont_unroll]] for(int i=0;i<16;++i) {
        float a=mix(start,end,pow(float(i)/16.,2.));
        float b=mix(start,end,pow(float(i+1)/16.,2.));
        float h=spectralHeight(pos,dir,(a+b)*.5);
        vec2 optics=airOptics(h,rangeM);
        float source=bb.band.w>=1.5?optics.y*bandExitance(spectralTemperature(h))/PI:skyMapL(dir);
        spectralAccumulate(optics.x*(b-a),source,trans,radiance);
    }
}
// Native cloud objects retain their density, shape and integration precision.
// Build a 64-bit candidate set once per ray instead of visiting every object
// at every march sample. z is a diagnostic reference switch (all-object scan).
bool spectralCloudRay(vec3 pos,vec3 dir,out float first,out float last,out uvec2 mask) {
    mask=uvec2(0);
    if(bb.nativeCloudInfo.w<.5||bb.spectralOptions.z>.5)return cloudSlab(pos,dir,first,last);
    vec3 point=(bb.sceneToCloud*vec4(pos,1)).xyz,direction=mat3(bb.sceneToCloud)*dir;
    first=1e6;last=0.;
    for(int i=0;i<int(bb.nativeCloudInfo.x);++i) {
        vec2 span=nativeCloudInterval(bb.nativeClouds[i],point,direction,1e5);
        if(span.y>span.x){mask[i/32]|=1u<<uint(i%32);first=min(first,span.x);last=max(last,span.y);}
    }
    return last>first;
}
float spectralCloudDensity(vec3 p,float distance,uvec2 mask) {
    if(bb.nativeCloudInfo.w<.5||bb.spectralOptions.z>.5)return cloudDensity(p,distance);
    vec3 point=(bb.sceneToCloud*vec4(p,1)).xyz;
    float density=0.;
    for(int word=0;word<2;++word) {
        uint bits=mask[word];
        while(bits!=0u) {
            int i=findLSB(bits)+word*32;bits&=bits-1u;
            density+=nativeCloudDensity(bb.nativeClouds[i],point,max(1.,distance*bb.oceanOpt.z));
        }
    }
    return nativeCloudExtinction(density);
}
float spectralCloudSunOD(vec3 p) {
    if(bb.nativeCloudInfo.w<.5||bb.spectralOptions.z>.5)return cloudSunOD(p);
    vec3 direction=normalize(ub.env2.xyz);float first,last;uvec2 mask;
    if(!spectralCloudRay(p,direction,first,last,mask))return 0.;
    float step=(last-first)/4.,od=0.;
    for(int i=0;i<4;++i)od+=spectralCloudDensity(p+direction*(first+(float(i)+.5)*step),step,mask)*step;
    return od;
}
float spectralTransportRange(vec3 pos,vec3 dir,float distance,float background,bool cloud,float first,float last,uvec2 mask) {
    float trans=1.,radiance=0.;
    first=clamp(first,0.,distance);last=clamp(last,0.,distance);
    if(!cloud||last<=first) {
        spectralAirSegment(pos,dir,0.,distance,distance,trans,radiance);
        return radiance+trans*background;
    }
    spectralAirSegment(pos,dir,0.,first,distance,trans,radiance);
    // Optical-depth weighted Planck source, not a single cloud-base temperature.
    // SWIR is a single-scattering + diffuse-sky closure. Droplet albedo remains
    // an explicit assumed input until measured microphysical data are available.
    float step=(last-first)/48.;
    float g=.7,mu=dot(dir,normalize(ub.env2.xyz));
    float phase=(1.-g*g)/(4.*PI*pow(1.+g*g-2.*g*mu,1.5));
    float albedo=bb.band.w<1.5?bb.spectralOptions.y:0.;
    float ambient=skyMapL(vec3(0,1,0));
    [[dont_unroll]] for(int i=0;i<48;++i) {
        float t=first+(float(i)+.5)*step;
        vec3 p=pos+dir*t;float h=spectralHeight(pos,dir,t);
        float cloudExt=spectralCloudDensity(p,t,mask)*cloudExtPerKm()*.001;
        vec2 air=airOptics(h,distance);
        float airExt=air.x,total=cloudExt+airExt;
        if(total>0.) {
            float B=bandExitance(spectralTemperature(h))/PI;
            float sourceCloud=(1.-albedo)*B;
            if(albedo>0. && cloudExt>1.e-7)
                sourceCloud+=albedo*(ub.env.z*phase*exp(-spectralCloudSunOD(p))+ambient);
            float sourceAir=bb.band.w>=1.5?air.y*B:skyMapL(dir);
            spectralAccumulate(total*step,(cloudExt*sourceCloud+airExt*sourceAir)/total,trans,radiance);
        }
        if(trans<.001)break;
    }
    spectralAirSegment(pos,dir,last,distance,distance,trans,radiance);
    return radiance+trans*background;
}
float spectralTransport(vec3 pos,vec3 dir,float distance,float background) {
    float first,last;uvec2 mask;
    bool cloud=spectralCloudRay(pos,dir,first,last,mask);
    return spectralTransportRange(pos,dir,distance,background,cloud,first,last,mask);
}
float spectralSky(vec3 pos,vec3 dir) {
    // Reflections must not sample a sky ray below a wave's local horizon.
    dir=vec3(dir.x,max(0.,dir.y),dir.z);
    dir=dot(dir,dir)>1.e-10?normalize(dir):vec3(0,1,0);
    float b=6371000.*dir.y;
    float end=2.*6371000.*max(0.,18000.-pos.y)/(sqrt(b*b+2.*6371000.*max(0.,18000.-pos.y))+b+1.e-6);
    float first,last;uvec2 mask;
    // Clear sky LUT is the high-quality CPU integration of the same profile.
    if(!spectralCloudRay(pos,dir,first,last,mask))return skyMapL(dir);
    float background=bb.band.w>=1.5?0.:skyMapL(dir);
    return spectralTransportRange(pos,dir,end,background,true,first,last,mask);
}

float spectralDiffuseSky() {
    // Hemispheric closure for unresolved diffuse illumination. Resolved mirror
    // directions still integrate the actual cloud objects, never this average.
    float clear=skyMapL(vec3(0,1,0));
    float B=bandExitance(spectralTemperature(max(0.,bb.band2.z)))/PI;
    float cloud=bb.band.w>=1.5?B:(1.-bb.spectralOptions.y)*B+
        bb.spectralOptions.y*(ub.env.z/(4.*PI)+clear);
    return mix(clear,cloud,clamp(bb.band3.y,0.,1.));
}
