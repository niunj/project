#ifndef NATIVE_VOXEL_ATMOSPHERE_GLSL
#define NATIVE_VOXEL_ATMOSPHERE_GLSL

#include "../earth_atmosphere_optics.glsl"

#ifndef NATIVE_ATMOSPHERE_NO_TEXTURES
layout(set=0,binding=3) uniform sampler2D nativeStarMap;
layout(set=0,binding=4) uniform sampler2D nativeMoonMap;
#endif

const float nativeFlatteningRatio=.00673949674;
const float nativeEarthRadius=6371000.0;
const float nativePi=3.14159265359;
// The unresolved deep-night background excludes scattered moonlight. Its
// diffuse emission is kept below the radiance of a moonlit surface.
const float nativeDarkSkyGreen=1.8e-7;

// Relative to the WGS84 ellipsoid in the local chart. Slant transport uses
// local up and an effective atmospheric radius to retain metre-scale precision.
float nativeAltitude(vec3 point) {
    vec3 radial=point-voxelFrame.planetCentre.xyz;
    float axis=dot(radial,voxelFrame.planetAxis.xyz);
    return sqrt(max(0.0,dot(radial,radial)+nativeFlatteningRatio*axis*axis))-6378137.0;
}

vec3 nativeAirUp(vec3 point) {
    vec3 radial=point-voxelFrame.planetCentre.xyz;
    return nativeUnit(radial+voxelFrame.planetAxis.xyz*(nativeFlatteningRatio*dot(radial,voxelFrame.planetAxis.xyz)),
                      vec3(0,1,0));
}

vec2 nativeAirSphereInterval(float height,float mu,float top) {
    float radial=nativeEarthRadius+height;
    float projected=radial*mu;
    float offset=(height-top)*(radial+nativeEarthRadius+top);
    float discriminant=projected*projected-offset;
    if(discriminant<0.0)return vec2(1.0,-1.0);
    float root=-projected+(projected>0.0?-1.0:1.0)*sqrt(discriminant);
    if(abs(root)<.0001)return vec2(-projected);
    float other=offset/root;
    return vec2(min(root,other),max(root,other));
}

vec2 nativeAirInterval(float height,float mu,float limit,out bool ground) {
    vec2 air=nativeAirSphereInterval(height,mu,EARTH_AIR_TOP);
    air.x=max(air.x,0.0);
    air.y=min(air.y,limit);
    vec2 surface=nativeAirSphereInterval(height,mu,0.0);
    ground=surface.x>=0.0&&surface.x<=surface.y&&surface.x<=air.y;
    if(ground)air.y=min(air.y,surface.x);
    return air;
}

float nativeSlantHeight(float height,float mu,float distance) {
    float r=nativeEarthRadius+height;
    float delta=distance*(2.0*r*mu+distance);
    return max(.001,height+delta/(sqrt(max(1.0,r*r+delta))+r));
}

float nativeSlantCosine(float height,float mu,float distance,float newHeight) {
    return clamp(((nativeEarthRadius+height)*mu+distance)/(nativeEarthRadius+newHeight),-1.0,1.0);
}

vec3 nativeAirScales() {return vec3(8500.0,1200.0,max(10.0,voxelFrame.atmosphere.y));}

float nativeAirAerosols() {return clamp(voxelFrame.stellarX.w,.35,8.0);}

// A curved exponential column. The Chapman approximation has the correct
// vertical and tangent limits and remains finite at grazing angles.
vec3 nativeUpwardColumn(float height,float mu,vec3 scales) {
    vec3 slope=.5*(mu+sqrt(mu*mu+8.0*scales/(nativePi*(nativeEarthRadius+height))));
    return exp(-height/scales)*scales/max(vec3(1.e-5),slope);
}

vec3 nativeSegmentColumns(float height,float mu,float distance,float endHeight,vec3 scales) {
    float endMu=nativeSlantCosine(height,mu,distance,endHeight);
    // For a finite valley sightline, subtracting two Chapman columns
    // biases horizontal extinction and loses precision near the tangent.
    // Integrate the actual curved chord instead. The two-point rule
    // handles both rising slopes and a denser layer beneath the eye.
    // Fade to the long-path solution for steep or very long chords.
    float longPath=max(smoothstep(24000.,65000.,distance),
        smoothstep(1.1,3.2,abs(endHeight-height)/min(scales.y,scales.z)));
    vec3 nearColumn=vec3(0);
    if(longPath<1.) {
        float lo=nativeSlantHeight(height,mu,distance*.2113248654);
        float hi=nativeSlantHeight(height,mu,distance*.7886751346);
        nearColumn=.5*distance*(exp(-lo/scales)+exp(-hi/scales));
        if(longPath<=0.)return nearColumn;
    }
    vec3 beginColumn=nativeUpwardColumn(height,abs(mu),scales);
    vec3 endColumn=nativeUpwardColumn(endHeight,abs(endMu),scales);
    vec3 slant=abs(beginColumn-endColumn);
    if(mu<0. && endMu>0.) {
        float low=nativeSlantHeight(height,mu,-(nativeEarthRadius+height)*mu);
        slant=max(vec3(0),2.0*nativeUpwardColumn(low,0.0,scales)-beginColumn-endColumn);
    }
    return mix(nearColumn,slant,longPath);
}

vec3 nativeExtinction(vec3 columns,float fogExtinction) {
    return EARTH_AIR_RAYLEIGH*columns.x+vec3(EARTH_AIR_MIE_EXTINCT*nativeAirAerosols()*columns.y+fogExtinction*columns.z);
}

float nativeVisibleColumn(vec2 interval,float begin,float end) {
    return max(0.0,min(end,interval.y)-max(begin,interval.x));
}

float nativePrecipitationFadeColumn(float height,float mu,float begin,float end,vec2 fade) {
    if(end<=begin)return 0.0;
    vec3 sampleHeights=vec3(nativeSlantHeight(height,mu,begin),nativeSlantHeight(height,mu,.5*(begin+end)),
        nativeSlantHeight(height,mu,end));
    vec3 density=clamp((fade.y-sampleHeights)/(fade.y-fade.x),0.0,1.0);
    return (end-begin)*dot(density,vec3(1.0,4.0,1.0))/6.0;
}

float nativePrecipitationColumn(float height,float mu,float begin,float end,vec2 fade) {
    if(height>=fade.y&&mu>=0.0)return 0.0;
    if(height+end<=fade.x)return end-begin;
    float first=begin<=0.0?height:nativeSlantHeight(height,mu,begin);
    float last=nativeSlantHeight(height,mu,end);
    if(max(first,last)<=fade.x)return end-begin;
    vec2 shell=nativeAirSphereInterval(height,mu,fade.y);
    vec2 segment=vec2(max(shell.x,begin),min(shell.y,end));
    if(segment.y<=segment.x)return 0.0;
    vec2 full=nativeAirSphereInterval(height,mu,fade.x);
    full=clamp(full,segment.xx,segment.yy);
    if(full.y<=full.x)return nativePrecipitationFadeColumn(height,mu,segment.x,segment.y,fade);
    return full.y-full.x+nativePrecipitationFadeColumn(height,mu,segment.x,full.x,fade)+
        nativePrecipitationFadeColumn(height,mu,full.y,segment.y,fade);
}

float nativeOzoneColumn(float height,float mu,float begin,float end) {
    // Two concentric bands approximate a broad ozone profile centred at
    // 25 km. Integrate intersections so paths above the layer lose no light
    // to ozone and a grazing path accumulates the correct finite column.
    float envelope=nativeVisibleColumn(nativeAirSphereInterval(height,mu,47000.0),begin,end)-
        nativeVisibleColumn(nativeAirSphereInterval(height,mu,10000.0),begin,end);
    float core=nativeVisibleColumn(nativeAirSphereInterval(height,mu,33000.0),begin,end)-
        nativeVisibleColumn(nativeAirSphereInterval(height,mu,17000.0),begin,end);
    return max(0.0,.26*envelope+.47*core);
}

float nativeGeometricHorizon(float height) {
    float r=nativeEarthRadius+height;
    return -sqrt(max(0.0,height*(r+nativeEarthRadius)))/r;
}

vec3 nativeAirglow(float height,float mu,float sunMu) {
    const float layerHeight=90000.0;
    if(height>=layerHeight||sunMu>=-.14)return vec3(0);
    // Van Rhijn's slant column for an optically thin emission shell. Keep
    // a finite width at the limb and fade before entering the layer. The
    // emission shares the scene-linear night background's light budget.
    float radiusRatio=(nativeEarthRadius+height)/(nativeEarthRadius+layerHeight);
    float slant=inversesqrt(max(.055,1.0-radiusRatio*radiusRatio*(1.0-mu*mu)));
    float night=1.0-smoothstep(-.29,-.14,sunMu);
    float below=1.0-smoothstep(68000.0,layerHeight,height);
    return vec3(.70,1.0,.78)*(.52*nativeDarkSkyGreen*slant*night*below);
}

// Same spherical column and angular closure tables for the sky, ocean,
// terrain and the direct beam. Squared sampling resolves the horizon.
#include "native_voxel_lighting_tables.glsl"
vec3 nativeColumnLut(float h,float mu) {
    if(voxelFrame.options.z==0u)return vec3(0);
    vec2 q=sqrt(clamp(vec2(mu,h/EARTH_AIR_TOP),0.,1.))*vec2(31,23);
    ivec2 ij=min(ivec2(q),ivec2(30,22));
    int i=ij.x+32*ij.y;
    vec2 f=q-vec2(ij);
    return mix(mix(opticalDepth.airColumns[i].xyz,opticalDepth.airColumns[i+1].xyz,f.x),
               mix(opticalDepth.airColumns[i+32].xyz,opticalDepth.airColumns[i+33].xyz,f.x),f.y);
}
vec3 nativeDiffuseLut(float h,float mu) {
    if(voxelFrame.options.z==0u)return vec3(0);
    vec2 q=clamp(vec2(.8*(mu+.25),sqrt(max(0.,h/EARTH_AIR_TOP))),0.,1.)*vec2(23,15);
    ivec2 ij=min(ivec2(q),ivec2(22,14));
    int i=ij.x+24*ij.y;
    vec2 f=q-vec2(ij);
    return mix(mix(opticalResponse.airDiffuse[i].xyz,opticalResponse.airDiffuse[i+1].xyz,f.x),
               mix(opticalResponse.airDiffuse[i+24].xyz,opticalResponse.airDiffuse[i+25].xyz,f.x),f.y);
}

vec3 nativeAirBeam(float height,float mu,float radius) {
    float horizon=nativeGeometricHorizon(height);
    float width=radius*nativeEarthRadius/(nativeEarthRadius+height);
    float covered=smoothstep(-width,width,mu-horizon);
    if(covered<=0.0||height>1.0e8)return vec3(0);
    mu=max(mu,horizon);
    vec3 scales=nativeAirScales();
    vec3 columns=nativeUpwardColumn(height,abs(mu),scales);
    if(mu<0.0) {
        float low=nativeSlantHeight(height,mu,-(nativeEarthRadius+height)*mu);
        columns=max(vec3(0),2.0*nativeUpwardColumn(low,0.0,scales)-columns);
    }
    float ozone;
    if(mu>=0. && voxelFrame.skyMoment.w>0.) {
        vec3 lut=nativeColumnLut(height,mu);
        columns.xy=lut.xy;
        ozone=lut.z;
    } else ozone=nativeOzoneColumn(height,mu,0.0,1.e9);
    vec4 precipitation=voxelFrame.precipitationOptics;
    float precipExtinction=precipitation.x+precipitation.y;
    float fogCoefficient=max(0.0,voxelFrame.atmosphere.x-precipExtinction);
    float weatherDepth=0.0;
    if(precipExtinction>0.0)
        weatherDepth=precipExtinction*nativePrecipitationColumn(height,mu,0.0,1.e9,precipitation.zw);
    vec3 depth=nativeExtinction(columns,fogCoefficient)+EARTH_AIR_OZONE*ozone+weatherDepth;
    return covered*exp(-min(vec3(60),depth));
}

float nativeSkyWeather(float height) {
    float cloudy=mix(clamp(voxelFrame.stellarY.w,0.0,1.0),1.0,voxelFrame.celestial.y);
    float base=voxelFrame.precipitationWind.z, top=voxelFrame.precipitationWind.w;
    float depth=max(120.0,top-base);
    return mix(cloudy,1.0,smoothstep(base+.32*depth,top+max(90.0,.07*depth),height));
}

// The regional layer closes gaps beyond the resolved cloud objects. Integrate
// only the shell in front of this sky ray. Its normal optical depth belongs
// to the whole layer, independent of the time of day or the active camera.
float nativeDeckOpacity(float height,float mu,vec2 window,out float entry) {
    entry=window.x;
    float coverage=voxelFrame.regionalDeck.x*(1.0-voxelFrame.celestial.y);
    float base=voxelFrame.precipitationWind.z,top=voxelFrame.precipitationWind.w;
    if(coverage<=0.0||top<=base||(height>=top&&mu>=0.0)||window.y<=window.x)return 0.0;
    vec2 inner=nativeAirSphereInterval(height,mu,base);
    vec2 outer=nativeAirSphereInterval(height,mu,top);
    float lengthM=nativeVisibleColumn(outer,window.x,window.y)-nativeVisibleColumn(inner,window.x,window.y);
    entry=clamp(height<base?inner.y:outer.x,window.x,window.y);
    float depth=voxelFrame.regionalDeck.y*max(0.0,lengthM)/(top-base);
    return coverage*(depth>16.0?1.0:1.0-exp(-depth));
}

vec3 nativePlanetarySkyIrradiance(float sunCosine);
#include "native_voxel_planet_cloud.glsl"

vec3 nativePlanetarySkyIrradiance(float sunCosine) {
    float day=smoothstep(-.095,.38,sunCosine);
    float twilight=smoothstep(-.23,-.035,sunCosine)*(1.0-smoothstep(-.04,.18,sunCosine));
    return voxelFrame.celestial.x*(vec3(.105,.170,.270)*day+vec3(.027,.043,.094)*twilight)+
        vec3(.00017,.00022,.00037);
}

vec3 nativeSkyIrradianceAt(vec3 position) {
    vec3 regional=voxelFrame.skyRadiance.rgb;
    if(voxelFrame.surfaceSky[0].w>0.0 && voxelFrame.celestial.y<1.0) {
        float h=max(0.0,nativeAltitude(position));
        float base=voxelFrame.precipitationWind.z;
        float clear=smoothstep(base,max(base+100.0,voxelFrame.precipitationWind.w),h);
        vec3 receiver=mix(voxelFrame.surfaceSky[0].rgb,voxelFrame.surfaceSky[1].rgb,clear)*exp(-h/8500.0);
        regional=mix(regional,receiver,smoothstep(-.035,.105,voxelFrame.sunDirection.y));
    }
    if(voxelFrame.celestial.y<=0.0)return regional;
    float mu=dot(nativeAirUp(position),voxelFrame.sunDirection.xyz);
    return mix(regional,nativePlanetarySkyIrradiance(mu),voxelFrame.celestial.y);
}

vec3 nativeDiffuseSkyAt(vec3 point,vec3 n) {
    vec3 horizontal=nativeSkyIrradianceAt(point);
    if(voxelFrame.skyMoment.w==0.)return horizontal;
    float slope=1.-clamp(dot(n,nativeAirUp(point)),0.,1.);
    vec3 gain=vec3(1.,.89,.67)*dot(n,voxelFrame.skyMoment.xyz)+
        slope*(voxelFrame.skyContrast.rgb-voxelFrame.skyContrast.w);
    return horizontal*(1.+gain*(1.-voxelFrame.celestial.y));
}

// The same cloud receives the same diffuse irradiance in the primary
// view, background guide and reflected hemisphere, independent of eye height.
vec3 nativeCloudWorldPoint(vec3 local) {
    return voxelFrame.cloudOrigin.xyz+voxelFrame.cloudEast.xyz*local.x+
           voxelFrame.cloudUp.xyz*local.y+voxelFrame.cloudNorth.xyz*local.z;
}
vec3 nativeCloudGroundBounce() {
    // Broad lower hemisphere seen from cloud base, shared by camera,
    // background and water reflection. Regional daylight already includes
    // mean cloud cover. Never feed the primary cloud colour back into itself.
    vec3 up=voxelFrame.cloudUp.xyz;
    vec3 diffuse=nativeSkyIrradianceAt(voxelFrame.cloudOrigin.xyz);
    vec3 beam=voxelFrame.sunRadiance.rgb*max(0.,dot(up,voxelFrame.sunDirection.xyz))+
              voxelFrame.moonRadiance.rgb*max(0.,dot(up,voxelFrame.moonDirection.xyz));
    vec3 land=vec3(.156,.177,.128)*(1.-.29*clamp(voxelFrame.metrics.z,0.,1.));
    land=mix(land,vec3(.72,.76,.79),smoothstep(.03,1.,voxelFrame.metrics.w));
    vec3 albedo=mix(land,vec3(.066,.081,.091),voxelFrame.waterAppearanceOptics.y);
    return albedo*(diffuse+beam/nativePi);
}

// The first three zonal moments of the diffuse overcast sky above the
// horizon and Lambertian ground below it. Convolution with a phase function
// of anisotropy g multiplies its successive moments by 1, g and g squared.
// Keeping the signed viewing elevation distinguishes a sunless bank of mist
// seen against the sky from that same air seen against land or water.
float nativeOvercastScatter(float mu,float g,float groundAlbedo) {
    float isotropic=.5*(6.0/7.0+groundAlbedo);
    float dipole=.75*g*(1.0-groundAlbedo)*mu;
    float quadrupole=(15.0/112.0)*g*g*(3.0*mu*mu-1.0);
    return max(0.0,isotropic+dipole+quadrupole);
}

struct NativeAirOptics { vec3 transmission; vec3 scatter; };

float nativeAirOpticalCentroid(float heightChange,float scaleHeight) {
    // First moment of an exponential along a locally linear height chord.
    // Use its small-slope limit instead of subtracting two large terms.
    float tilt=clamp(heightChange/max(1.0,scaleHeight),-24.0,24.0);
    if(abs(tilt)<.22)return .5-tilt/12.0;
    return 1.0/tilt-1.0/(exp(tilt)-1.0);
}

vec2 nativeForwardPhase(float cosine) {
    // The visibility budget distinguishes suspended mist from falling water.
    // Fine aerosol and coarser hydrated particles redistribute light over
    // different solid angles. Use the same normalized lobes for either body.
    float mist=max(0.0,voxelFrame.atmosphere.x-dot(voxelFrame.precipitationOptics.xy,vec2(1)));
    float mistShare=mist/(mist+1.3e-4);
    float hydrated=smoothstep(.55,3.2,nativeAirAerosols());
    float fine=earthMiePhase(cosine,.64);
    float forward=earthMiePhase(cosine,mix(.83,.92,mistShare));
    return vec2(mix(fine,forward,.08+.28*hydrated),mix(fine,forward,.42+.42*mistShare));
}

NativeAirOptics nativeIntegrateAir(float eyeHeight,float mu,float start,float end,float sunMu,float sunCos,
                                  float lunarMu,float lunarCos,float solarScale,vec2 solarPhase,vec2 lunarPhase,bool cameraPath) {
    if(end<=start)return NativeAirOptics(vec3(1),vec3(0));
    float lengthM=end-start;
    float height=nativeSlantHeight(eyeHeight,mu,start);
    float startMu=nativeSlantCosine(eyeHeight,mu,start,height);
    float endHeight=nativeSlantHeight(eyeHeight,mu,end);
    vec3 scales=nativeAirScales();
    vec3 columns=nativeSegmentColumns(height,startMu,lengthM,endHeight,scales);
    vec3 molecular=EARTH_AIR_RAYLEIGH*columns.x;
    float aerosol=EARTH_AIR_MIE_SCATTER*nativeAirAerosols()*columns.y;
    vec4 precipitation=voxelFrame.precipitationOptics;
    float precipExtinction=precipitation.x+precipitation.y;
    float fogCoefficient=max(0.0,voxelFrame.atmosphere.x-precipExtinction);
    // Only primary rays cross the camera froxels. Allocate the shared
    // visibility budget by actual segment, including rays above the fog.
    vec4 grid=voxelFrame.mediumProfile;
    if(cameraPath&&grid.x>0.&&start<grid.y) {
        float overlap=end<=grid.y?columns.z:nativeSegmentColumns(height,startMu,grid.y-start,
            nativeSlantHeight(eyeHeight,mu,grid.y),scales).z;
        columns.z-=grid.x*min(columns.z,overlap);
    }
    float fog=fogCoefficient*columns.z;
    vec2 weatherDepth=vec2(0);
    if(precipExtinction>0.0)
        weatherDepth=precipitation.xy*nativePrecipitationColumn(eyeHeight,mu,start,end,precipitation.zw);
    float ozone=max(height,endHeight)<10000.0?0.0:nativeOzoneColumn(height,startMu,0.0,lengthM);
    vec3 extinction=nativeExtinction(columns,fogCoefficient)+EARTH_AIR_OZONE*ozone+weatherDepth.x+weatherDepth.y;

    // The beam illuminating a span should be evaluated where its optical
    // mass lies. This matters at low solar elevations: the geometric
    // midpoint of a tall span otherwise sees overly bright incident light.
    vec3 scatterMass=vec3(dot(molecular,vec3(.2126,.7152,.0722)),aerosol,.23*fog);
    float effectiveScale=dot(scatterMass,vec3(1.0))/max(1.e-12,dot(scatterMass,1.0/scales));
    float opticalCentre=nativeAirOpticalCentroid(endHeight-height,effectiveScale);
    float tangent=clamp((-(nativeEarthRadius+eyeHeight)*mu-start)/lengthM,0.0,1.0);
    float interiorTangent=smoothstep(.02,.25,min(tangent,1.0-tangent));
    float sampleDistance=start+lengthM*mix(opticalCentre,tangent,
        .70*interiorTangent*smoothstep(1000.0,30000.0,lengthM));
    float sampleHeight=nativeSlantHeight(eyeHeight,mu,sampleDistance);
    float receiverRadius=nativeEarthRadius+sampleHeight;
    float receiverSun=clamp(((nativeEarthRadius+eyeHeight)*sunMu+sampleDistance*sunCos)/receiverRadius,-1.0,1.0);
    float base=voxelFrame.precipitationWind.z;
    float deck=voxelFrame.horizon.w*(1.0-voxelFrame.celestial.y)*
        (1.0-smoothstep(base,max(base+100.0,voxelFrame.precipitationWind.w),sampleHeight));
    // Below a closed deck both background and finite rays use the receiver's
    // direct-light scale. The clear-sky halo scale belongs to the open sky.
    solarScale=mix(solarScale,1.15,deck);
    float sunRadius=max(.001,voxelFrame.atmosphere.z);
    vec3 beam=nativeAirBeam(sampleHeight,receiverSun,sunRadius)*vec3(1.0,.975,.945)*
        (nativeSkyWeather(sampleHeight)*voxelFrame.celestial.x);
    vec3 scatter=solarScale*beam*
        (molecular*earthRayleighPhase(sunCos)+aerosol*solarPhase.x);
    float lowSky=1.0-smoothstep(.04,.76,abs(mu));
    vec3 ambient=mix(mix(voxelFrame.zenith.rgb,voxelFrame.horizon.rgb,lowSky),
        nativePlanetarySkyIrradiance(receiverSun),voxelFrame.celestial.y);
    // A bounded diffuse approximation preserves twilight and overcast color
    // across consumers while the angular single-scatter term supplies halos.
    float daylight=smoothstep(-.24,.19,receiverSun);
    float twilight=smoothstep(-.23,-.052,receiverSun)*(1.0-smoothstep(-.045,.11,receiverSun));
    vec3 ambientAir=.24*daylight*max(vec3(0),ambient)+.045*twilight*vec3(.29,.48,1.0);
    // Standard dry-air multiple scattering fades into the measured
    // overcast source; rain, snow and local fog remain separate media.
    vec3 multiple=solarScale*voxelFrame.celestial.x*nativeDiffuseLut(sampleHeight,receiverSun);
    float airWeight=.84*(1.-deck)*smoothstep(-.16,.03,receiverSun)*voxelFrame.skyMoment.w;
    scatter+=(molecular+vec3(aerosol))*mix(ambientAir,multiple*nativeSkyWeather(sampleHeight),airWeight);
    vec3 diffuseFog=max(vec3(0),mix(voxelFrame.fog.rgb,ambient,voxelFrame.celestial.y));
    // The authored visibility already budgets this residual extinction.
    // Split its source into broad sky fill and weak directional mist scatter.
    // The same sun-to-sample transmission keeps low, wet cloud decks subdued.
    // Haze above a ridge sees the upper hemisphere. Close to the
    // anti-solar horizon much of the optical mass can already be in
    // Earth's shadow, while the upper molecular path is still sunlit.
    // Keep the directional beam below separate from this diffuse fill.
    float clearAir=(1.-deck)*(1.-voxelFrame.celestial.y)*
        (1.-smoothstep(.00012,.00060,fogCoefficient+precipExtinction));
    float evening=smoothstep(-.18,-.06,receiverSun)*(1.-smoothstep(.04,.24,receiverSun));
    float twilightSide=evening*smoothstep(-.85,.94,-sunCos);
    float skyFraction=smoothstep(-.09,.06,receiverSun-nativeGeometricHorizon(sampleHeight));
    vec3 upperFill=max(vec3(0),voxelFrame.zenith.rgb);
    vec3 hemi=mix(diffuseFog,upperFill,.32+.48*twilightSide);
    vec3 fogSource=mix(.68*diffuseFog,hemi*(.40+.12*skyFraction),clearAir);
    vec3 weatherLight=mix(voxelFrame.fog.rgb,ambient,.34);
    vec3 rainSource=.63*weatherLight,snowSource=.82*weatherLight;
    if(deck>0.0) {
        float albedo=mix(.16,.72,clamp(voxelFrame.metrics.w,0.0,1.0));
        float sampleMu=nativeSlantCosine(eyeHeight,mu,sampleDistance,sampleHeight);
        vec3 incident=voxelFrame.skyRadiance.rgb;
        fogSource=mix(fogSource,incident*nativeOvercastScatter(sampleMu,.64,albedo),deck);
        rainSource=mix(rainSource,incident*nativeOvercastScatter(sampleMu,.83,albedo),deck);
        snowSource=mix(snowSource,incident*nativeOvercastScatter(sampleMu,.54,albedo),deck);
    }
    scatter+=fog*(fogSource+.12*solarScale*beam*solarPhase.y);
    if(precipExtinction>0.0) {
        // Larger rain drops favor forward scatter. Snow aggregates
        // return more of the diffuse light from the overcast sky.
        scatter+=rainSource*weatherDepth.x+snowSource*weatherDepth.y;
        scatter+=solarScale*beam*(.23*weatherDepth.x*earthMiePhase(sunCos,.83)+
            .19*weatherDepth.y*earthMiePhase(sunCos,.54));
    }
    if(voxelFrame.moonRadiance.w>.01&&sunMu<.06&&dot(voxelFrame.moonIncident.rgb,vec3(1))>1.e-10) {
        float receiverMoon=clamp(((nativeEarthRadius+eyeHeight)*lunarMu+sampleDistance*lunarCos)/receiverRadius,-1.0,1.0);
        vec3 moonBeam=nativeAirBeam(sampleHeight,receiverMoon,max(.001,voxelFrame.atmosphere.w));
        // The atmospheric sample above the cloud sees the incident Moon.
        // Beneath the deck use the same reduced irradiance as the ground.
        float openSky=smoothstep(base,max(base+100.0,voxelFrame.precipitationWind.w),sampleHeight);
        vec3 lunarIrradiance=voxelFrame.moonIncident.rgb*mix(1.0/voxelFrame.moonDirection.w,1.0,openSky);
        vec3 lunarScatter=molecular*earthRayleighPhase(lunarCos)+aerosol*lunarPhase.x+.12*fog*lunarPhase.y;
        if(precipExtinction>0.0)
            lunarScatter+=.23*weatherDepth.x*earthMiePhase(lunarCos,.83)+.19*weatherDepth.y*earthMiePhase(lunarCos,.54);
        scatter+=moonBeam*lunarIrradiance*24.0*lunarScatter;
    }
    vec3 transmission=exp(-min(vec3(60),extinction));
    return NativeAirOptics(transmission,scatter*(1.0-transmission)/max(vec3(1.e-7),extinction));
}

float nativeAirSplit(vec2 window,float closest,float fraction) {
    float middle=(closest-window.x)/(window.y-window.x);
    if(fraction<middle) {
        float relative=(middle-fraction)/max(.0001,middle);
        return mix(closest,window.x,relative*relative);
    }
    float relative=(fraction-middle)/max(.0001,1.0-middle);
    return mix(closest,window.y,relative*relative);
}

NativeAirOptics nativeAirPath(float height,float mu,vec2 window,float sunMu,float sunCos,
                             float moonMu,float moonCos,float solarScale,int steps,float refinement,bool cameraPath) {
    NativeAirOptics optics=NativeAirOptics(vec3(1),vec3(0));
    vec2 solarPhase=nativeForwardPhase(sunCos);
    vec2 lunarPhase=vec2(0);
    if(voxelFrame.moonRadiance.w>.01&&sunMu<.06&&dot(voxelFrame.moonIncident.rgb,vec3(1))>1.e-10)
        lunarPhase=nativeForwardPhase(moonCos);
    float closest=clamp(-(nativeEarthRadius+height)*mu,window.x,window.y);
    // A grazing path intersects both the ozone band and the much
    // narrower molecular limb. Resolve the tangent on each side at orbit.
    if(height>65000.&&window.y-window.x>200000.) {
        float tangent=nativeSlantHeight(height,mu,closest);
        if(tangent<65000.)steps=max(steps,tangent<26000.?12:7);
    }
    // During twilight a single long interval can straddle the solar
    // terminator. Split the *same* incident path on the sunward and
    // antisolar sides. Keep angular coverage and night radiance intact.
    float dusk=smoothstep(-.22,-.10,sunMu)*(1.-smoothstep(.065,.21,sunMu));
    float grazing=dusk*(1.-smoothstep(.09,.42,abs(mu)))*
        (1.-smoothstep(4500.,18000.,height))*smoothstep(18000.,82000.,window.y-window.x);
    int baseSteps=steps;
    if(steps>=3 && grazing>0.)steps=max(steps,8);
    float start=window.x;
    for(int step=0;step<steps;++step) {
        float u=float(step+1)/float(steps);
        // Allocate the new intervals towards the observer rather than
        // spending every sample on the far tangent behind the haze.
        // Grow the new intervals from zero at existing knots. This
        // avoids a luminance discontinuity at the edge of the twilight
        // cone, where the number of active quadrature points changes.
        float knot=steps==baseSteps?u:floor(u*float(baseSteps))/float(baseSteps);
        float split=nativeAirSplit(window,closest,knot);
        float end=step==steps-1?window.y:
            mix(window.x,mix(split,mix(window.x,window.y,u*u),grazing),refinement);
        NativeAirOptics span=nativeIntegrateAir(height,mu,start,end,sunMu,sunCos,moonMu,moonCos,solarScale,solarPhase,lunarPhase,cameraPath);
        optics.scatter+=optics.transmission*span.scatter;
        optics.transmission*=span.transmission;
        start=end;
    }
    return optics;
}

NativeAirOptics nativeAirPath(float height,float mu,vec2 window,float sunMu,float sunCos,
                             float moonMu,float moonCos,float solarScale,int steps) {
    return nativeAirPath(height,mu,window,sunMu,sunCos,moonMu,moonCos,solarScale,steps,1.0,false);
}

vec3 nativeCloudInAir(vec3 linearRadiance,NativePlanetCloudSample cloud,float height,float mu,vec2 window,
                      float sunMu,float sunCos,float moonMu,float moonCos,float solarScale) {
    if(cloud.opacity<=0.0)return linearRadiance;
    // Only air in front of the cloud contributes to the cloud pixel. Preserve
    // the full ray for the unoccupied fraction and filter HDR before tone mapping.
    window.y=min(window.y,cloud.distance);
    NativeAirOptics foreground=window.y>window.x?
        nativeAirPath(height,mu,window,sunMu,sunCos,moonMu,moonCos,solarScale,2):
        NativeAirOptics(vec3(1),vec3(0));
    return mix(linearRadiance,cloud.radiance*foreground.transmission+foreground.scatter,cloud.opacity);
}

// Continue the advected moisture ridges of CloudRuntime::organizeBank
// outside the local object chart. Both camera and reflection rays use
// distances in weather space, never a noise field tied to screen UVs.
float nativeFrontLift(vec2 p,vec2 wind,float phase) {
    float speed=length(wind);
    vec2 axis=speed>.0001?wind/speed:vec2(1,0);
    float along=dot(p,axis),across=dot(p,vec2(-axis.y,axis.x));
    float ridge=.39*across+1.32*sin(.154*along+phase)+phase;
    float front=.51*sin(ridge)+.29*cos(.235*along-.58*ridge)+.20*sin(.91*across+.21*along+phase);
    float calm=.54*sin(.34*p.y+phase)+.46*cos(.26*p.x-phase);
    return smoothstep(0.,1.,.52+.78*mix(calm,front,smoothstep(0.,4.,speed)));
}

NativePlanetCloudSample nativeDistantDeck(vec3 eye,vec3 ray,float height,float mu,float limit) {
    NativePlanetCloudSample deck=NativePlanetCloudSample(vec3(0),0.0,0.0);
    float closed=smoothstep(.52,.89,voxelFrame.precipitation.w);
    float cover=max(closed,smoothstep(.28,.93,voxelFrame.regionalDeck.z));
    float weight=1.-voxelFrame.planetaryCloud.w;
    float base=voxelFrame.precipitationWind.z;
    float depth=voxelFrame.precipitationWind.w-base;
    if(voxelFrame.options.w==0u||cover*weight<=0.||depth<=0.||limit<=18000.)return deck;
    // Clip the visible curved segment against terrain and the inner shell.
    float bottom=base+.045*depth,top=base+.94*depth;
    vec2 shell=nativeAirSphereInterval(height,mu,top);
    float start=max(18000.,shell.x),end=min(limit,shell.y);
    if(end<=start)return deck;
    vec2 inner=nativeAirSphereInterval(height,mu,bottom);
    if(inner.y>inner.x) {
        if(inner.x>start)end=min(end,inner.x);
        else if(inner.y>start)start=inner.y;
    }
    if(end<=start)return deck;
    vec3 east=voxelFrame.cloudEast.xyz,north=voxelFrame.cloudNorth.xyz;
    vec3 origin=eye-voxelFrame.cloudOrigin.xyz;
    vec2 chart=vec2(dot(origin,east),dot(origin,north));
    vec2 slope=vec2(dot(ray,east),dot(ray,north));
    vec3 travel=voxelFrame.precipitationTravel.xxy*vec3(1,0,1);
    vec2 shift=vec2(dot(travel,east),dot(travel,north));
    vec2 wind=vec2(dot(voxelFrame.precipitationWind.xy,east.xz),dot(voxelFrame.precipitationWind.xy,north.xz));
    vec3 sun=voxelFrame.sunDirection.xyz;
    // Fixed logarithmic distance cells avoid stretching every sample
    // over a different strip of terrain when a ray grazes the shell.
    // Start at the first occupied cell; clip edge cells to actual depth.
    const float ratio=1.18;
    float cell=18000.*pow(ratio,floor(log(start/18000.)/log(ratio)));
    float moisture=voxelFrame.cloudPhysics.z;
    vec2 beamAxis=vec2(dot(sun,east),dot(sun,north));
    float pixelAngle=2.*nativeSkyPixelRadius();
    for(int i=0;i<16&&cell<end;++i) {
        float nearM=max(start,cell);
        cell*=ratio;
        float farM=min(end,cell),stepM=farM-nearM;
        if(stepM<=0.)continue;
        float distance=.5*(nearM+farM);
        vec2 location=chart+distance*slope;
        float fade=smoothstep(23500.,43600.,max(abs(location.x),abs(location.y)))*
                   smoothstep(18000.,32500.,distance);
        if(fade<=0.)continue;
        vec2 p=(location-shift)*.001;
        float lift=nativeFrontLift(p,wind,voxelFrame.regionalDeck.w);
        float h=(nativeSlantHeight(height,mu,distance)-base)/depth;
        // Filter sub-kilometre detail as grazing intervals get wider.
        float patchiness=nativePlanetCloudNoise(vec3(.21*p,h*.63));
        float fine=nativePlanetCloudNoise(vec3(.59*p+patchiness,h*1.4));
        // The transverse footprint remains narrow even for long cells.
        // Retain crown structure across the ray but filter the path length.
        float spread=smoothstep(4800.,21000.,stepM);
        lift=mix(lift,.52,.56*spread);
        fine=mix(fine,.5,.78*spread);
        // Advected, sheared thermal heads. Sample across the viewing
        // cone, not at the full length of the grazing radial cell.
        float footprint=pixelAngle*distance;
        float resolve=(1.-smoothstep(100.,470.,footprint))*(1.-.57*spread);
        vec2 domain=p+vec2(.78*fine,.64*patchiness)-.025*h*wind;
        vec3 crest=vec3(mat2(.80,-.60,.60,.80)*domain*1.34,h*2.45+1.7*patchiness);
        float bud=nativePlanetCloudNoise(crest);
        float roll=1.-abs(2.*bud-1.);
        float feather=0.;
        if(footprint<225.&&resolve>.02) {
            vec3 curls=crest.yzx*2.79+vec3(1.6*bud,.74*roll,1.3*fine);
            feather=(nativePlanetCloudNoise(curls)-.5)*(1.-smoothstep(49.,225.,footprint));
        }
        float turret=resolve*((roll-.67)*.66+(bud-.5)*.72+.54*feather);
        float cap=clamp(.21+.34*lift+.26*patchiness+.13*fine+.29*turret,.15,.94);
        float halfSpan=.5*abs(nativeSlantHeight(height,mu,farM)-nativeSlantHeight(height,mu,nearM))/depth;
        // Convolve the vertical ramps with the segment footprint. A long
        // interval cannot miss a thin crown just because its midpoint did.
        float blur=min(.46,halfSpan);
        float profile=smoothstep(.045-blur,.16+blur,h)*(1.-smoothstep(cap-.19-blur,cap+blur,h));
        float shoulder=smoothstep(.06,.70,h);
        float field=.43*lift+.36*patchiness+.21*fine+.10*(moisture-.5)
                    +(.13+.30*shoulder)*turret;
        float occupied=mix(smoothstep(.68-.38*cover,.96-.38*cover,field),1.,closed);
        float tau=.00090*min(stepM,5200.)*profile*occupied*fade*cover;
        float a=(1.-deck.opacity)*(1.-exp(-tau));
        if(a<=0.)continue;
        float muSun=max(0.,dot(nativeAirUp(eye+distance*ray),sun));
        float light=exp(-.0017*depth*max(0.,cap-h)*occupied/max(.22,muSun));
        // Compare the sunward shoulder against the local crown. Keep
        // broad penumbrae when the angular footprint hides individual buds.
        float neighbour=nativePlanetCloudNoise(crest+vec3(mat2(.80,-.60,.60,.80)*beamAxis*.56,.17*muSun));
        float slope=resolve*shoulder*(bud-neighbour);
        light=mix(light,.42+.24*patchiness,smoothstep(.08,.42,halfSpan));
        light=clamp(light+.53*slope+.18*turret,.025,1.);
        vec3 beam=voxelFrame.cloudSun.rgb*muSun*(.22+.72*light);
        vec3 lunar=voxelFrame.moonRadiance.rgb*voxelFrame.moonDirection.w*max(0.,voxelFrame.moonDirection.y);
        deck.radiance+=a*(beam+.63*lunar+voxelFrame.skyRadiance.rgb*(.48+.36*light));
        deck.distance+=a*distance;
        deck.opacity+=a;
        if(deck.opacity>.995)break;
    }
    if(deck.opacity>0.) {
        deck.radiance/=deck.opacity;
        deck.distance/=deck.opacity;
        deck.opacity*=weight;
    }
    return deck;
}

float nativeSkyPixelRadius() {
    mat4 clip=voxelFrame.cameraClip;
    float horizontal=length(vec3(clip[0].x,clip[1].x,clip[2].x));
    float vertical=length(vec3(clip[0].y,clip[1].y,clip[2].y));
    return max(.000015,max(voxelFrame.metrics.x/max(.01,horizontal),voxelFrame.metrics.y/max(.01,vertical)));
}

float nativeRefraction(float elevation,float height) {
    float degreesUp=degrees(elevation);
    if(degreesUp>23.0||degreesUp<-3.0||height>95000.0)return 0.0;
    float h=max(-1.0,degreesUp);
    float bending=1.02/(60.0*tan(radians(h+10.3/(h+5.11))));
    return radians(bending)*exp(-height/9400.0)*smoothstep(-3.0,-1.0,degreesUp)*(1.0-smoothstep(17.0,23.0,degreesUp));
}

struct NativeCelestialDisc {
    vec2 position;
    vec3 east,up;
    float coverage;
};

float nativeDiscCoverage(float separation, float pixel) {
    // Area of the unit disk inside an equal-area circular pixel footprint.
    // An unresolved moon contributes its projected area, including as the
    // camera pans across a pixel boundary.
    if(separation>=1.0+pixel)return 0.0;
    if(separation<=abs(1.0-pixel))return min(1.0,1.0/(pixel*pixel));
    if(pixel<.025) {
        float x=clamp((separation-1.0)/pixel,-1.0,1.0);
        return (acos(x)-x*sqrt(max(0.0,1.0-x*x)))/nativePi;
    }
    float a=clamp((separation*separation+1.0-pixel*pixel)/(2.0*separation),-1.0,1.0);
    float b=clamp((separation*separation+pixel*pixel-1.0)/(2.0*separation*pixel),-1.0,1.0);
    float first=acos(a)-a*sqrt(max(0.0,1.0-a*a));
    float second=acos(b)-b*sqrt(max(0.0,1.0-b*b));
    return clamp((first/(pixel*pixel)+second)/nativePi,0.0,1.0);
}

NativeCelestialDisc nativeDisc(vec3 ray,vec3 body,vec3 zenith,float radius,float height,float pixelRadius) {
    if(dot(ray,body)<cos(radius+2.0*pixelRadius+.018))return NativeCelestialDisc(vec2(0),vec3(0),vec3(0),0);
    float cosine=clamp(dot(body,zenith),-1.0,1.0);
    float elevation=asin(cosine);
    vec3 east=nativeUnit(cross(zenith,body),nativeUnit(cross(voxelFrame.stellarX.xyz,body),vec3(1,0,0)));
    vec3 up=cross(body,east);
    float bend=nativeRefraction(elevation,height);
    float compression=clamp(1.0+(nativeRefraction(elevation+radius,height)-nativeRefraction(elevation-radius,height))/
        (2.0*radius),.70,1.12);
    vec3 apparentUp=up*cos(bend)-body*sin(bend);
    vec2 coords=vec2(dot(ray,east),dot(ray,apparentUp)/compression)/sin(radius);
    float rho=length(coords);
    float pixel=max(1.e-5,(2.0/sqrt(nativePi))*pixelRadius/(radius*sqrt(compression)));
    return NativeCelestialDisc(coords/max(1.0,rho),east,up,nativeDiscCoverage(rho,pixel));
}

vec3 nativeCelestialDirection(vec3 direction) {
    return vec3(dot(direction,voxelFrame.stellarX.xyz),dot(direction,voxelFrame.stellarY.xyz),
        dot(direction,voxelFrame.planetAxis.xyz));
}

float nativeNightContrast(float moonMu,float moonCos,vec3 airRadiance) {
    float phase=voxelFrame.moonRadiance.w;
    float moonAbove=phase*phase*smoothstep(-.016,.24,moonMu);
    float glare=pow(max(0.0,moonCos),38.0);
    float background=dot(airRadiance,vec3(.2126,.7152,.0722));
    // Visibility under a changing luminous background. Keep the darkest,
    // moonless parts of the sky available to the faint catalogued stars.
    return 1.0/(1.0+moonAbove*(.9+2.7*glare)+8.0*background);
}

#ifndef NATIVE_ATMOSPHERE_NO_TEXTURES
vec3 nativeStarRadiance(vec3 celestial,float sunMu,float pixelRadius) {
    float declination=asin(clamp(celestial.z,-1.0,1.0));
    vec2 uv=vec2(fract(atan(celestial.y,celestial.x)/(2.0*nativePi)),.5-declination/nativePi);
    ivec2 dimension=textureSize(nativeStarMap,0);
    vec2 coordinate=uv*vec2(dimension);
    ivec2 cell=clamp(ivec2(coordinate),ivec2(0),dimension-1);
    vec4 record=texelFetch(nativeStarMap,cell,0);
    if(record.b==0.0)return vec3(0);
    vec2 offset=(record.rg*255.0-128.0)*(4.0/127.0);
    vec2 local=coordinate-(vec2(cell)+.5);
    local.x*=max(.004,cos(declination));
    vec2 separation=(local-offset)*(nativePi/float(dimension.y));
    // Integral of a point-like stellar source is independent of display
    // resolution. Filter with the pixel footprint and a small optical PSF.
    float variance=1.e-8+.72*pixelRadius*pixelRadius;
    float radiusSquared=dot(separation,separation)/variance;
    if(radiusSquared>12.0)return vec3(0);
    float magnitude=8.0-10.0*record.b;
    float flux=1.0e-10*pow(10.0,-.4*magnitude);
    float radiance=flux*exp(-.5*radiusSquared)/(2.0*nativePi*variance);
    float bv=2.52*record.a-.32;
    vec3 tint=mix(vec3(.70,.84,1.0),vec3(1),smoothstep(-.32,.60,bv));
    tint=mix(tint,vec3(1.0,.78,.62),smoothstep(.60,2.20,bv));
    float visibility=1.0-smoothstep(-.292,-.12,sunMu);
    float brightVisibility=1.0-smoothstep(-.18,-.070,sunMu);
    return tint*radiance*mix(brightVisibility,visibility,smoothstep(.0,4.5,magnitude));
}

vec3 nativeLunarDisc(NativeCelestialDisc disc,vec3 moon,vec3 sun,float radius,float pixelRadius) {
    vec2 p=disc.position;
    float towardObserver=sqrt(max(0.0,1.0-dot(p,p)));
    // Ray/sphere intersection expressed without subtracting the Earth–Moon
    // distance twice. The surface near the limb curves away from the viewer.
    float sinRadius=sin(radius),cosRay=sqrt(max(0.0,1.0-sinRadius*sinRadius*dot(p,p)));
    vec3 skyOffset=p.x*disc.east+p.y*disc.up;
    vec3 smoothNormal=skyOffset*(cosRay-sinRadius*towardObserver)
                    -moon*(sinRadius*dot(p,p)+cosRay*towardObserver);
    vec3 north=voxelFrame.lunarPole.xyz,prime=voxelFrame.lunarPrime.xyz;
    if(dot(north,north)<.5) {
        // Legacy authored sky with no UTC-driven Moon-fixed frame.
        float ra=radians(269.9949),dec=radians(66.5392);
        vec3 pole=voxelFrame.stellarX.xyz*(cos(ra)*cos(dec))+voxelFrame.stellarY.xyz*(sin(ra)*cos(dec))+
            voxelFrame.planetAxis.xyz*sin(dec);
        north=nativeUnit(pole-moon*dot(pole,moon),disc.up);
        prime=-moon;
    }
    vec3 east=cross(north,prime);
    float latitude=clamp(dot(smoothNormal,north),-1.0,1.0);
    vec2 uv=vec2(.5+atan(dot(smoothNormal,east),dot(smoothNormal,prime))/(2.0*nativePi),
        .5-asin(latitude)/nativePi);
    vec2 size=vec2(textureSize(nativeMoonMap,0));
    uv.y=clamp(uv.y,.5/size.y,1.0-.5/size.y);
    float span=clamp(1.2*pixelRadius*size.y/(radius*nativePi),1.0,16.0);
    vec2 texel=span/size;
    float mip=log2(span);
    vec2 terrain=textureLod(nativeMoonMap,uv,mip).rg;
    vec2 elevation=21.0*vec2(
        textureLod(nativeMoonMap,uv+vec2(texel.x,0),mip).g-textureLod(nativeMoonMap,uv-vec2(texel.x,0),mip).g,
        textureLod(nativeMoonMap,uv+vec2(0,texel.y),mip).g-textureLod(nativeMoonMap,uv-vec2(0,texel.y),mip).g);
    vec2 angularScale=(nativePi*1737.4)*vec2(2.0*max(.13,sqrt(max(0.0,1.0-latitude*latitude))),1.0);
    vec2 slope=elevation/(2.0*texel*angularScale);
    vec3 localEast=nativeUnit(cross(north,smoothNormal),east);
    vec3 localNorth=cross(smoothNormal,localEast);
    vec3 relief=nativeUnit(smoothNormal-slope.x*localEast+slope.y*localNorth,smoothNormal);
    vec3 moonToSun=nativeUnit(sun-moon*voxelFrame.lunarPrime.w,sun);
    float incidence=max(0.0,dot(relief,moonToSun));
    float emission=max(.015,dot(relief,-moon*cosRay-sinRadius*skyOffset));
    float reflection=mix(2.0*incidence/max(.026,incidence+emission),incidence,.24);
    float earthshine=.009*pow(clamp(.5+.5*dot(moon,moonToSun),0.0,1.0),2.0);
    float irradiance=dot(voxelFrame.moonIncident.rgb,vec3(.2126,.7152,.0722));
    vec3 tint=irradiance>1.e-12?voxelFrame.moonIncident.rgb/irradiance:vec3(1.09,.987,.86);
    return tint*terrain.r*(voxelFrame.zenith.w*reflection+.19*earthshine);
}
#endif

#include "native_voxel_storm_light.glsl"

// Broad flash term, independent of the narrow discharge. It is evaluated
// outside the indirect-light cache and decays immediately with the pulse.
vec3 nativeLightningGlow(vec3 position) {
    float pulse=voxelFrame.lightningLower.w;
    if(pulse<=0.0)return vec3(0);
    return nativeStormCloudGlow(position,voxelFrame.lightningUpper.xyz,pulse);
}

vec3 nativeLightningDiffuse(vec3 position,vec3 normal) {
    if(voxelFrame.lightningLower.w<=0.0)return vec3(0);
    vec3 offset=voxelFrame.lightningUpper.xyz-position;
    float cosine=max(dot(normal,nativeUnit(offset,vec3(0,1,0))),0.0);
    float attenuation=exp(-min(8.0,length(offset)*max(.00002,.28*voxelFrame.atmosphere.x)));
    return nativeLightningGlow(position)*((.20+1.8*cosine)*attenuation);
}

vec3 nativeLightningSkyGlow(vec3 origin,vec3 direction) {
    if(voxelFrame.lightningLower.w<=0.0)return vec3(0);
    vec3 offset=voxelFrame.lightningUpper.xyz-origin;
    float distance=length(offset);
    float alignment=max(0.0,dot(direction,nativeUnit(offset,vec3(0,1,0))));
    float attenuation=exp(-min(8.0,distance*max(.00002,.24*voxelFrame.atmosphere.x)));
    return nativeLightningTint*(.63*voxelFrame.lightningLower.w*attenuation*pow(alignment,32.0));
}

vec3 nativeSkyRadianceAt(vec3 origin,vec3 direction,bool disks,float pixelRadius,int steps) {
    vec3 sun=voxelFrame.sunDirection.xyz;
    if(voxelFrame.options.z==0u) {
        float above=sqrt(clamp(direction.y,0.0,1.0));
        vec3 sky=voxelFrame.skyRadiance.rgb*mix(vec3(1.45,1.35,1.18),vec3(.61,.91,1.55),above);
        sky+=voxelFrame.sunRadiance.rgb*.15*pow(max(dot(direction,sun),0.0),16.0);
        if(disks) {
            float radius=max(.001,voxelFrame.atmosphere.z);
            float coverage=1.0-smoothstep(max(0.0,radius-pixelRadius),radius+pixelRadius,length(direction-sun));
            sky+=8.0*voxelFrame.sunRadiance.rgb*coverage;
        }
        return sky;
    }

    vec3 up=nativeAirUp(origin);
    float height=max(.001,nativeAltitude(origin));
    float mu=clamp(dot(direction,up),-1.0,1.0);
    float sunMu=dot(sun,up),sunCos=clamp(dot(sun,direction),-1.0,1.0);
    vec3 moon=voxelFrame.moonDirection.xyz;
    float moonMu=dot(moon,up),moonCos=clamp(dot(moon,direction),-1.0,1.0);
    float sunRadius=max(.001,voxelFrame.atmosphere.z);
    bool ground;
    vec2 window=nativeAirInterval(height,mu,1.e9,ground);
    // Separate extraterrestrial background from the emitting air layer;
    // the latter is added once below, after the same chromatic extinction.
    const vec3 spaceRadiance=vec3(.40,.48,.70)*nativeDarkSkyGreen;
    vec3 groundRadiance=nativeSkyIrradianceAt(origin)*.085;
    vec3 sky;
    vec3 airTransmission;
    // Filter the tangency only where a background pixel straddles the
    // limb. The regional ground mist has no resolved profile at the far
    // horizon. Its finite spread softens the opaque boundary at altitude.
    float horizon=nativeGeometricHorizon(height);
    float limb=mu-horizon;
    // Subpixel coverage of a celestial ray by the solid planet. This must
    // remain narrower than the atmospheric mist blend below.
    float cosineScale=nativeEarthRadius/(nativeEarthRadius+height);
    float pixelMu=pixelRadius*cosineScale;
    float skyCoverage=smoothstep(-pixelMu,pixelMu,limb);
    float entry=window.x;
    float ceiling=ground?0.0:nativeDeckOpacity(height,mu,window,entry)*skyCoverage;
    float distantMist=.024*smoothstep(750.0,3500.0,height)*(1.0-smoothstep(12500.0,40000.0,height))*
        smoothstep(.00014,.00039,voxelFrame.atmosphere.x);
    float limbWidth=cosineScale*max(clamp(2.8*pixelRadius,.0013,.011),distantMist);
    if(ceiling>=1.0) {
        // No celestial background is visible behind this optically thick ray.
        sky=vec3(0);
        airTransmission=vec3(0);
    } else if(height>4.0&&abs(limb)<limbWidth&&window.y>window.x) {
        // Each probe rejoins the unfiltered ray with the same derivative
        // at its edge of the transition, preventing a second horizon line.
        float open=smoothstep(-limbWidth,limbWidth,limb);
        float below=mu-2.0*limbWidth*open;
        float above=mu+2.0*limbWidth*(1.0-open);
        bool occluded;
        vec2 groundWindow=nativeAirInterval(height,below,1.e9,occluded);
        vec2 spaceWindow=nativeAirInterval(height,above,1.e9,occluded);
        NativeAirOptics nearLimb=nativeAirPath(height,below,groundWindow,sunMu,sunCos,moonMu,moonCos,
            EARTH_AIR_SOLAR_SCALE,steps);
        NativeAirOptics farLimb=nativeAirPath(height,above,spaceWindow,sunMu,sunCos,moonMu,moonCos,
            EARTH_AIR_SOLAR_SCALE,steps);
        sky=mix(groundRadiance*nearLimb.transmission+nearLimb.scatter,
            spaceRadiance*farLimb.transmission+farLimb.scatter,open);
        airTransmission=farLimb.transmission;
    } else {
        NativeAirOptics optics=window.y>window.x?
            nativeAirPath(height,mu,window,sunMu,sunCos,moonMu,moonCos,EARTH_AIR_SOLAR_SCALE,steps,1.,all(equal(origin,voxelFrame.eye.xyz))):
            NativeAirOptics(vec3(1),vec3(0));
        sky=(ground?groundRadiance:spaceRadiance)*optics.transmission+optics.scatter;
        airTransmission=optics.transmission;
        // A sea-level pixel can see part of a disc even when the centre
        // ray strikes the ground before traversing the full air column.
        if(ground&&skyCoverage>0.0)airTransmission=nativeAirBeam(height,horizon+.0001,.0001);
    }
    // Put the unresolved deck at its geometric cloud base. Integrate the
    // path up to the deck just as for any finite receiver. In particular,
    // at grazing angles the falloff comes from the actual visibility and
    // cloud-base distance instead of mixing an unattenuated horizon colour.
    if(ceiling>0.0) {
        float exitMu=nativeSlantCosine(height,mu,entry,nativeSlantHeight(height,mu,entry));
        // Use the normalized overcast daylight distribution only while the
        // sun illuminates it. The nocturnal boundary receives diffuse sky light.
        float daylight=clamp(voxelFrame.horizon.w/max(1.e-6,voxelFrame.regionalDeck.x),0.0,1.0);
        vec3 boundary=voxelFrame.skyRadiance.rgb*mix(1.0,(3.0/7.0)*(1.0+2.0*max(0.0,exitMu)),daylight);
        if(entry>window.x) {
            NativeAirOptics front=nativeAirPath(height,mu,vec2(window.x,entry),sunMu,sunCos,
                moonMu,moonCos,EARTH_AIR_SOLAR_SCALE,1,1.,all(equal(origin,voxelFrame.eye.xyz)));
            boundary=front.scatter+front.transmission*boundary;
        }
        sky=mix(sky,boundary,ceiling);
    }
    vec3 nightTransmission=vec3(0);
    if(skyCoverage>0.0&&sunMu<-.070) {
        vec3 throughSky=skyCoverage*(1.0-ceiling)*airTransmission;
        sky+=throughSky*nativeAirglow(height,mu,sunMu);
        nightTransmission=throughSky*nativeNightContrast(moonMu,moonCos,sky);
        if(sunMu<-.14) {
            float dark=1.0-smoothstep(-.292,-.14,sunMu);
            // The catalog and Milky Way remain scene-linear for sensors and
            // reflections.  This gain is applied only in the display sky
            // branch (`disks`), matching the eye-adapted star backgrounds
            // used by high-quality planetarium/globe renderers.
            // Keep the diffuse Milky Way below the catalogue point sources;
            // increasing its gain here would turn the dust lane into a flat
            // grey band after display exposure.
            sky+=((disks?3.0e6:1.0)*nativeDarkSkyGreen)*dark*nightTransmission*
                earthGalacticRadiance(nativeCelestialDirection(direction));
        }
    }
    if(disks&&skyCoverage>0.0) {
        NativeCelestialDisc solar=nativeDisc(direction,sun,up,sunRadius,height,pixelRadius);
        float solarVisible=skyCoverage*solar.coverage*(1.0-ceiling);
#ifndef NATIVE_ATMOSPHERE_NO_TEXTURES
        float moonRadius=max(.001,voxelFrame.atmosphere.w);
        NativeCelestialDisc lunar=nativeDisc(direction,moon,up,moonRadius,height,pixelRadius);
        solarVisible*=1.0-lunar.coverage;
#endif
        if(solarVisible>0.0) {
            float limb=.34+.66*pow(max(0.0,1.0-dot(solar.position,solar.position)),.32);
            // Keep the renderer's clear-Sun HDR reference, but attenuate
            // each channel through the actual column. Orbital distance
            // changes integrated flux via area, not intrinsic brightness.
            float relativeRadius=.00465047/sin(sunRadius);
            // The solar disc subtends a tiny solid angle. A fixed SDR
            // peak makes the disc vanish before the haze becomes opaque.
            // Retain HDR headroom for the attenuated disc without widening
            // the geometric radius or applying the halo a second time.
            float surfaceBrightness=82.*voxelFrame.celestial.x*relativeRadius*relativeRadius;
            sky+=surfaceBrightness*solarVisible*limb*airTransmission*vec3(1.0,.982,.945);
        }
#ifndef NATIVE_ATMOSPHERE_NO_TEXTURES
        if(sunMu<-.070)
            // The HYG subset is intentionally dimmed for a photographic
            // rather than planetarium-white star field.  B−V tint stays in
            // the linear value so bright blue/red stars remain distinguishable.
            sky+=(1.0-lunar.coverage)*nightTransmission*6.8e6*
                nativeStarRadiance(nativeCelestialDirection(direction),sunMu,pixelRadius);
        if(lunar.coverage>0.0)
            sky+=skyCoverage*lunar.coverage*(1.0-ceiling)*airTransmission*nativeLunarDisc(lunar,moon,sun,moonRadius,pixelRadius);
#endif
    }
    if(disks&&!ground&&voxelFrame.lightningLower.w>0.0) {
        sky+=nativeLightningSkyGlow(origin,direction);
        // The depth-aware cloud resolve emits the channel on capable devices.
        if(voxelFrame.lightningUpper.w<float(0x800000u))
            sky+=nativeStormChannel(origin,direction,voxelFrame.lightningLower,voxelFrame.lightningUpper,
                pixelRadius,160000.0,vec3(voxelFrame.atmosphere.x,0.0,160000.0));
    }
    if(voxelFrame.celestial.y>0.0) {
        // The curved air column already resolves the illuminated limb.
        // Reflected rays intersect the same cloud shell as camera rays.
        NativePlanetCloudSample cloud=nativePlanetCloudTrace(origin,direction,ground?window.y:1.e9);
        sky=nativeCloudInAir(sky,cloud,height,mu,window,sunMu,sunCos,moonMu,moonCos,EARTH_AIR_SOLAR_SCALE);
    }
    NativePlanetCloudSample deck=nativeDistantDeck(origin,direction,height,mu,ground?window.y:1.e9);
    sky=nativeCloudInAir(sky,deck,height,mu,window,sunMu,sunCos,moonMu,moonCos,EARTH_AIR_SOLAR_SCALE);
    return max(vec3(0),sky);
}

vec3 nativeSkyRadianceAt(vec3 origin,vec3 direction,bool disks) {
    return nativeSkyRadianceAt(origin,direction,disks,nativeSkyPixelRadius(),disks?5:1);
}

vec3 nativeSkyRadiance(vec3 direction,bool disks) {
    return nativeSkyRadianceAt(voxelFrame.eye.xyz,direction,disks);
}

vec3 nativeAirTransmissionAt(vec3 eye,vec3 radiance,vec3 worldPoint,out vec3 transmittance,bool orbitalSeaSurface) {
    transmittance=vec3(1);
    if(voxelFrame.options.z==0u)return radiance;
    vec3 offset=worldPoint-eye;
    float distance=length(offset);
    if(distance<.1)return radiance;
    vec3 direction=offset/distance;
    vec3 up=nativeAirUp(eye);
    float height=max(.001,nativeAltitude(eye));
    if(orbitalSeaSurface) {
        // Coarse bathymetry columns and their chord error can place the first
        // optical receiver kilometres under water. The air path terminates
        // at sea level while the terrain depth and IDs remain available.
        vec2 sea=nativePlanetCloudShell(eye,direction,0.0);
        if(sea.x>0.0&&sea.x<=sea.y)distance=mix(distance,sea.x,voxelFrame.celestial.y);
    }
    float mu=clamp(dot(direction,up),-1.0,1.0);
    bool ground;
    vec2 window=nativeAirInterval(height,mu,distance,ground);
    if(window.y<=window.x)return radiance;
    vec3 sun=voxelFrame.sunDirection.xyz,moon=voxelFrame.moonDirection.xyz;
    float sunMu=dot(sun,up),sunCos=clamp(dot(sun,direction),-1.0,1.0);
    float moonMu=dot(moon,up),moonCos=clamp(dot(moon,direction),-1.0,1.0);
    // Introduce the extra quadrature intervals continuously as paths grow.
    // An abrupt switch changes the scattering estimate even at fixed weather.
    float refinement=smoothstep(7500.0,20000.0,window.y-window.x);
    // Background sky includes its display-calibrated halo. Bring finite
    // paths back to the receiver's HDR scale, with a continuous low-elevation
    // blend into the full atmospheric horizon.
    float longHorizon=(1.0-smoothstep(.035,.24,abs(mu)))*smoothstep(4500.0,48000.0,distance)*
        (1.0-smoothstep(5000.0,95000.0,height));
    // Front-to-back haze is accumulated by optical distance. A fixed
    // geometric ramp produces an artificial white stripe on distant
    // ridges at sunset, particularly when looking away from the Sun.
    float altitudeFade=1.-smoothstep(2000.,8500.,height);
    float grazingPath=1.-smoothstep(.055,.28,abs(mu));
    float airMass=distance*(13.558e-6+EARTH_AIR_MIE_EXTINCT*nativeAirAerosols());
    float farPath=smoothstep(.27,1.38,airMass)*grazingPath;
    // Blend by range as well as air mass. Keep the illuminated
    // upper slopes distinct from the valley aerosol layer.
    float solarScale=mix(6.,EARTH_AIR_SOLAR_SCALE,mix(longHorizon,farPath,.54*altitudeFade));
    float highView=max(voxelFrame.celestial.y,smoothstep(1800.0,11000.0,height));
    if(highView>0.0) {
        float receiverMu=abs(dot(direction,nativeAirUp(worldPoint)));
        float grazing=1.0-smoothstep(.065,.55,receiverMu);
        // A distant tangent receiver and the adjacent open sky see the
        // same source radiance in their common foreground air column.
        float orbitalTangent=(1.0-smoothstep(.018,.16,receiverMu))*
            smoothstep(55000.0,170000.0,distance)*voxelFrame.celestial.y;
        solarScale=mix(solarScale,mix(2.1,mix(9.0,EARTH_AIR_SOLAR_SCALE,orbitalTangent),grazing),highView);
    }
    NativeAirOptics optics=nativeAirPath(height,mu,window,sunMu,sunCos,moonMu,moonCos,solarScale,
        refinement>0.0?3:1,refinement,all(equal(eye,voxelFrame.eye.xyz)));
    NativePlanetCloudSample cloud=nativePlanetCloudTrace(eye,direction,distance);
    transmittance=optics.transmission*(1.0-cloud.opacity);
    vec3 color=nativeCloudInAir(radiance*optics.transmission+optics.scatter,cloud,height,mu,window,
        sunMu,sunCos,moonMu,moonCos,solarScale);
    NativePlanetCloudSample deck=nativeDistantDeck(eye,direction,height,mu,distance);
    transmittance*=1.0-deck.opacity;
    return nativeCloudInAir(color,deck,height,mu,window,sunMu,sunCos,moonMu,moonCos,solarScale);
}

vec3 nativeAirTransmissionAt(vec3 eye,vec3 radiance,vec3 worldPoint,out vec3 transmittance) {
    return nativeAirTransmissionAt(eye,radiance,worldPoint,transmittance,false);
}

vec3 nativeAirTransmission(vec3 radiance,vec3 worldPoint,out vec3 transmittance) {
    return nativeAirTransmissionAt(voxelFrame.eye.xyz,radiance,worldPoint,transmittance);
}

vec3 nativeAirTransmission(vec3 radiance,vec3 worldPoint) {
    vec3 transmittance;
    return nativeAirTransmission(radiance,worldPoint,transmittance);
}

vec3 nativeAmbientFresnel(vec3 f0,float roughness,float cosine) {
    // Broad microfacet lobes average the grazing Fresnel peak over a wider cone.
    float edge=1.0-clamp(cosine,0.0,1.0);
    float edge2=edge*edge;
    vec3 grazing=max(f0,vec3(1.0-.84*roughness));
    return f0+(grazing-f0)*(edge2*edge2*edge);
}

#ifdef NATIVE_SURFACE_SKY
#include "native_voxel_reflected_sky.glsl"
vec3 nativeGlossySky(vec3 origin,vec3 direction,float roughness) {
    // The frame's shared HDR skylight represents the diffuse limit of the
    // reflection lobe. A broad lobe should not pick one bright horizon ray.
    float filtered=smoothstep(.38,.83,roughness);
    vec3 diffuse=nativeSkyIrradianceAt(origin);
    if(filtered>=1.0)return diffuse;
    return mix(nativeDirectionalSky(origin,direction,roughness),diffuse,filtered);
}
#endif

#endif
