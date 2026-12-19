#ifndef NATIVE_VOXEL_PLANET_CLOUD_GLSL
#define NATIVE_VOXEL_PLANET_CLOUD_GLSL

// Unit ECEF coordinates keep the weather pattern continuous across the
// longitude seam and polar caps, including when the world chart changes.
vec3 nativePlanetCloudCoordinate(vec3 radial) {
    vec2 equatorial=vec2(dot(radial,voxelFrame.stellarX.xyz),dot(radial,voxelFrame.stellarY.xyz));
    float c=voxelFrame.celestial.z,s=voxelFrame.celestial.w;
    vec3 earthFixed=vec3(c*equatorial.x+s*equatorial.y,-s*equatorial.x+c*equatorial.y,
        dot(radial,voxelFrame.planetAxis.xyz));
    vec4 drift=voxelFrame.planetaryCloudAdvection;
    earthFixed.xy=mat2(drift.x,drift.y,-drift.y,drift.x)*earthFixed.xy;
    earthFixed.xz=mat2(drift.z,drift.w,-drift.w,drift.z)*earthFixed.xz;
    return normalize(earthFixed);
}

float nativePlanetCloudHash(ivec3 cell) {
    uvec3 bits=uvec3(cell)*uvec3(1597334677u,3812015801u,2798796415u);
    uint mixed=bits.x^bits.y^bits.z;
    mixed=(mixed^(mixed>>16u))*0x7feb352du;
    mixed=(mixed^(mixed>>15u))*0x846ca68bu;
    return float(mixed>>8u)*(1.0/16777216.0);
}

float nativePlanetCloudNoise(vec3 position) {
    ivec3 cell=ivec3(floor(position));
    vec3 t=fract(position);
    t=t*t*(3.0-2.0*t);
    vec2 a=vec2(mix(nativePlanetCloudHash(cell),nativePlanetCloudHash(cell+ivec3(1,0,0)),t.x),
        mix(nativePlanetCloudHash(cell+ivec3(0,1,0)),nativePlanetCloudHash(cell+ivec3(1,1,0)),t.x));
    vec2 b=vec2(mix(nativePlanetCloudHash(cell+ivec3(0,0,1)),nativePlanetCloudHash(cell+ivec3(1,0,1)),t.x),
        mix(nativePlanetCloudHash(cell+ivec3(0,1,1)),nativePlanetCloudHash(cell+ivec3(1,1,1)),t.x));
    return mix(mix(a.x,a.y,t.y),mix(b.x,b.y,t.y),t.z);
}

float nativeSkyPixelRadius();

// The pressure/front field varies over hundreds of kilometres. A short
// atmospheric column can share its displacement and large-scale coverage
// while still sampling every kilometre-scale cloudlet along either ray.
struct NativeCloudWeatherColumn {vec3 shear;float cover;};
NativeCloudWeatherColumn nativeCloudWeatherColumn(vec3 coordinate) {
    const vec3 offset=vec3(19.7,41.1,9.3);
    vec3 east=vec3(-coordinate.y,coordinate.x,0.0);
    vec3 shear=.29*(nativePlanetCloudNoise(coordinate*4.3+offset)-.5)*east;
    // Deform fronts in the tangent plane of the sphere. Zonal trade
    // winds converge near the equator, subtropical subsidence opens gaps,
    // and midlatitude frontal systems curl with opposite hemispheric signs.
    float lat=abs(coordinate.z);
    float belt=exp(-25.*(lat-.72)*(lat-.72));
    float dry=exp(-49.*(lat-.41)*(lat-.41));
    vec3 north=vec3(0,0,1)-coordinate*coordinate.z;
    vec3 synoptic=coordinate*11.+offset;
    float pressure=nativePlanetCloudNoise(synoptic);
    float frontWave=nativePlanetCloudNoise(synoptic.yzx+2.7*pressure);
    shear+=.077*belt*coordinate.z*((pressure-.5)*east+(frontWave-.5)*north);
    vec3 front=coordinate+shear;
    float broad=nativePlanetCloudNoise(front*vec3(7,7,14)+offset.yzx);
    float filament=nativePlanetCloudNoise(front*vec3(28,28,60)+offset);
    float cells=nativePlanetCloudNoise(front*91.0+2.8*filament);
    float convergence=.06*exp(-lat*lat*65.)-.064*dry+.019*belt;
    float band=1.-smoothstep(.015,.17,abs(pressure+.18*(frontWave-.5)-.49));
    float field=.33*broad+.24*filament+.15*cells+convergence+.11*belt*(band-.42);
    // Moisture convergence favours long bands with dry slots on
    // either side. Coordinates already include accumulated wind travel.
    vec4 weather=voxelFrame.cloudPhysics;
    float supply=smoothstep(.24,.90,weather.z);
    float lift=band*(.35+.65*belt);
    field+=(supply-.5)*.052+(.045+.09*supply)*(lift-.38)+.035*weather.w;
    shear+=.012*weather.y*(filament-.5)*east;
    return NativeCloudWeatherColumn(shear,field);
}

float nativePlanetColumnDensity(vec3 coordinate, NativeCloudWeatherColumn weather,
                                float heightFraction,float footprintM) {
    vec3 front=coordinate+weather.shear;
    float fine=nativePlanetCloudNoise(front*267.0+.7*heightFraction);
    // Nested kilometre-scale cloud clusters break up the otherwise smooth
    // continental weather field in near orbit. Filter unresolved octaves
    // toward their mean as the camera recedes rather than sharpening noise.
    float clusters=.5,tufts=.5;
    float clusterWeight=1.0-smoothstep(2000.0,8400.0,footprintM);
    float tuftWeight=1.0-smoothstep(450.0,2100.0,footprintM);
    if(clusterWeight>0.0)
        clusters=mix(.5,nativePlanetCloudNoise(front*730.0+3.2*fine+.42*heightFraction),clusterWeight);
    if(tuftWeight>0.0)
        tufts=mix(.5,nativePlanetCloudNoise(front*2900.0+3.4*clusters+.65*heightFraction),tuftWeight);
    vec4 physics=voxelFrame.cloudPhysics;
    float caps=(clusters-.5)*(.06+.12*physics.x)+(tufts-.5)*.075;
    // In the stratosphere a kilometre-scale cloud cell still spans tens
    // of pixels. Resolve entrainment at 540 / 170 m, with the same sample
    // support for view rays, near-sun probes and the projected ground shadow.
    float resolve=1.-smoothstep(115.,480.,footprintM);
    float filaments=0.;
    if(resolve>0.) {
        vec3 windAxis=vec3(-coordinate.y,coordinate.x,0.);
        vec3 q=coordinate+windAxis*(.000065*physics.y*heightFraction);
        float rolls=nativePlanetCloudNoise(q*11800.+vec3(tufts,clusters,fine)*1.4+.32*heightFraction);
        float torn=.5;
        if(footprintM<145.)
            torn=mix(nativePlanetCloudNoise(q*37500.+1.6*rolls+.48*heightFraction),.5,
                     smoothstep(32.,145.,footprintM));
        filaments=resolve*((rolls-.5)+.54*(torn-.5));
        caps+=filaments*(.11+.10*physics.x);
    }
    float shape=caps+weather.cover+.08*fine+.10*clusters+.05*tufts;
    float shellCover=voxelFrame.planetaryCloud.x;
    float threshold=mix(.726,.391,shellCover);
    float occupancy=smoothstep(threshold-.10,threshold+.16,shape)*
        smoothstep(.125,.26,shellCover);
    // A field of capped cells leaves clear gaps between its high crowns.
    // The continuous condensate profile also defines the sunward probe.
    float top=clamp(.35+caps+.49*clusters+.24*tufts+.12*fine,.40,1.0);
    float vertical=smoothstep(0.0,.15,heightFraction)*(1.0-smoothstep(top-.22,top,heightFraction));
    float cloudlets=smoothstep(.19,.70,.57*clusters+.30*tufts+.13*fine);
    return occupancy*occupancy*vertical*mix(.035,1.37,cloudlets)*max(.22,1.+filaments);
}

// Shell intersections account for the same flattening as nativeAltitude.
vec2 nativePlanetCloudShell(vec3 origin,vec3 ray,float altitude) {
    const float flattening=.00336408982;
    vec3 axis=voxelFrame.planetAxis.xyz;
    vec3 p=origin-voxelFrame.planetCentre.xyz;
    p+=flattening*dot(p,axis)*axis;
    vec3 v=ray+flattening*dot(ray,axis)*axis;
    float a=dot(v,v),b=dot(p,v);
    float radius=6378137.0+altitude;
    float dist=length(p);
    float c=(dist-radius)*(dist+radius);
    float discriminant=b*b-a*c;
    if(discriminant<0.0)return vec2(1.0,-1.0);
    float root=-b-(b>=0.0?1.0:-1.0)*sqrt(discriminant);
    if(abs(root)<.0001)return vec2(-b/a);
    return vec2(min(root/a,c/root),max(root/a,c/root));
}

float nativePlanetCloudShadow(vec3 position,vec3 sun) {
    vec4 shell=voxelFrame.planetaryCloud;
    if(shell.x<=.125||shell.z<=shell.y||nativeAltitude(position)>=shell.z)return 1.0;
    // Three-point Gauss integration over the actual sunward segment.
    // A receiver inside the bank sees only the part above it.
    float start=0.;
    if(nativeAltitude(position)<shell.y)start=max(0.,nativePlanetCloudShell(position,sun,shell.y).y);
    float span=nativePlanetCloudShell(position,sun,shell.z).y-start;
    if(span<=0.||dot(nativeAirUp(position),sun)<=0.)return 1.;
    vec3 centre=position+sun*(start+.5*span);
    NativeCloudWeatherColumn column=nativeCloudWeatherColumn(nativePlanetCloudCoordinate(centre-voxelFrame.planetCentre.xyz));
    float width=2.*nativeSkyPixelRadius()*length(position-voxelFrame.eye.xyz);
    float integral=0.;
    for(int i=-1;i<=1;++i) {
        vec3 point=centre+sun*(float(i)*.387298335*span);
        vec3 coord=nativePlanetCloudCoordinate(point-voxelFrame.planetCentre.xyz);
        NativeCloudWeatherColumn local=column;
        if(span>16000.)local=nativeCloudWeatherColumn(coord);
        float z=clamp((nativeAltitude(point)-shell.y)/(shell.z-shell.y),0.,1.);
        integral+=(i==0?8.:5.)*nativePlanetColumnDensity(coord,local,z,width);
    }
    return exp(-.0026*span*integral/18.);
}

struct NativePlanetCloudSample { vec3 radiance; float opacity,distance; };

NativePlanetCloudSample nativePlanetCloudTrace(vec3 origin,vec3 ray,float limit) {
    NativePlanetCloudSample cloud=NativePlanetCloudSample(vec3(0),0.0,0.0);
    float blend=voxelFrame.planetaryCloud.w;
    vec4 shell=voxelFrame.planetaryCloud;
    if(blend<=0.0||shell.x<=.125||shell.z<=shell.y)return cloud;
    vec2 region=nativePlanetCloudShell(origin,ray,shell.z);
    vec2 interior=nativePlanetCloudShell(origin,ray,shell.y);
    region=vec2(max(0.0,region.x),min(limit,region.y));
    if(interior.y>=0.0&&interior.x<=interior.y) {
        if(interior.x>region.x)region.y=min(region.y,interior.x);
        else region.x=max(region.x,interior.y);
    }
    if(region.y<=region.x)return cloud;

    vec3 sun=voxelFrame.sunDirection.xyz;
    float span=region.y-region.x;
    // Three samples are enough for a distant thumbnail but flatten the
    // illuminated cloud top when an orbital camera descends toward the
    // atmosphere.  Increase the quadrature only while the shell is in a
    // readable angular footprint; the far-orbit path keeps the old cheap
    // three-sample resolve.
    int steps=span>260000.0?3:(span>115000.0?4:(span>42000.0?5:6));
    if(region.x<65000.)steps=span<9500.?10:12;
    float stepSize=span/float(steps);
    float angularWidth=2.0*nativeSkyPixelRadius();
    NativeCloudWeatherColumn midpoint;
    float reuse=1.0-smoothstep(6500.0,16000.0,span);
    if(reuse>0.0)midpoint=nativeCloudWeatherColumn(nativePlanetCloudCoordinate(
        origin+ray*(.5*(region.x+region.y))-voxelFrame.planetCentre.xyz));
    for(int i=0;i<12;++i) {
        if(i>=steps)break;
        float distance=region.x+(float(i)+.5)*stepSize;
        vec3 p=origin+distance*ray;
        float h=nativeAltitude(p);
        float fraction=clamp((h-shell.y)/(shell.z-shell.y),0.0,1.0);
        float footprint=angularWidth*distance;
        vec3 coord=nativePlanetCloudCoordinate(p-voxelFrame.planetCentre.xyz);
        NativeCloudWeatherColumn weather;
        if(reuse>=1.0)weather=midpoint;
        else {
            weather=nativeCloudWeatherColumn(coord);
            if(reuse>0.0) {
                weather.cover=mix(weather.cover,midpoint.cover,reuse);
                weather.shear=mix(weather.shear,midpoint.shear,reuse);
            }
        }
        float density=nativePlanetColumnDensity(coord,weather,fraction,footprint);
        if(density<=.001)continue;
        float sunMu=dot(nativeAirUp(p),sun);
        vec3 beam=nativeAirBeam(h,sunMu,max(.001,voxelFrame.atmosphere.z));
        float diffuse=smoothstep(-.13,.24,sunMu);
        // A short forward probe supplies a stable self-shadow cue without
        // launching a second long cloud ray.  The probe is strongest in the
        // lower, denser half of the cloud and fades at the sun-facing crown.
        float probeDistance=min(stepSize*.72,.55*(shell.z-shell.y)/max(.25,abs(sunMu)));
        float probeHeight=clamp((nativeAltitude(p+sun*probeDistance)-shell.y)/(shell.z-shell.y),0.0,1.0);
        float probe=0.0;
        if(probeHeight>0.0&&probeHeight<1.0)
            probe=nativePlanetColumnDensity(nativePlanetCloudCoordinate(p+sun*probeDistance-
                voxelFrame.planetCentre.xyz),weather,probeHeight,footprint);
        // Trapezoidal optical depth keeps the first illuminated skin
        // independent of the length of an oblique primary step.
        float tau=.0013*(probe+density)*min(probeDistance,
            max(0.,shell.z-h)/max(.05,sunMu));
        // Integrate the rest of the sunward column instead of making a
        // shorter primary step artificially brighten a dense cloud.
        if(sunMu>.04&&footprint<3400.) {
            float remain=max(0.,(shell.z-h)/sunMu-probeDistance);
            float d=probeDistance+.45*remain;
            vec3 next=p+sun*d;
            float z=(nativeAltitude(next)-shell.y)/(shell.z-shell.y);
            if(z<1.&&remain>1.)
                tau+=.0026*remain*nativePlanetColumnDensity(nativePlanetCloudCoordinate(
                    next-voxelFrame.planetCentre.xyz),weather,z,max(footprint,.15*remain))*
                    (1.-smoothstep(950.,3400.,footprint));
        }
        float selfShadow=.15+.20*exp(-.23*tau)+.65*exp(-tau);
        float silver=.20*pow(max(0.0,dot(ray,sun)),12.0);
        // Direct beam is irradiance. A diffuse cloud top returns
        // albedo * irradiance / pi, not the unprojected incoming beam.
        // The first order retains a weak forward peak along the limb.
        float cosine=max(0.,sunMu);
        float crown=.72+.19*smoothstep(.25,.86,fraction);
        float incidence=mix(.18*cosine,.16+.84*cosine,diffuse);
        vec3 reflected=beam*(1.15/3.14159265)*crown*incidence*
            (selfShadow+silver*exp(-tau));
        vec3 diffuseSky=nativePlanetarySkyIrradiance(sunMu)*(.46+.36*selfShadow);
        vec3 light=voxelFrame.celestial.x*reflected+diffuseSky;
        float opacity=(1.0-cloud.opacity)*(1.0-exp(-stepSize*density*.0026));
        cloud.radiance+=light*opacity;
        cloud.distance+=distance*opacity;
        cloud.opacity+=opacity;
    }
    if(cloud.opacity>0.0) {
        cloud.radiance/=cloud.opacity;
        cloud.distance/=cloud.opacity;
        // Keep the physical optical depth exact.  The display path applies
        // its own bounded radiance/coverage treatment; this value is also
        // consumed by nativeAirTransmissionAt for sensor and reflection
        // queries and must therefore remain the authored density integral.
        cloud.opacity*=blend;
    }
    return cloud;
}

#endif
