#include <vsgraysim/render/NativeEnvironment.h>
#include <vsgraysim/render/NativeCloud.h>
#include <algorithm>

#include <cmath>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {
using namespace vsgraysim::render;
constexpr double degrees=180./std::numbers::pi;

void require(bool passed,const char* error) {
    if(!passed)throw std::runtime_error(error);
}

double declination(const NativeCelestialFrame& frame) {
    const auto& sun=frame.sunEcefM;
    return std::atan2(sun[2],std::hypot(sun[0],sun[1]))*degrees;
}

void verifyAdditionalCloudLayers() {
    NativeEnvironmentInput input;
    input.anchor={25.078,121.772,0.,0.};
    const auto primary=evaluateNativeEnvironment(input).clouds;
    input.additionalCloudLayers={{3750,4750,.22f},{7900,9000,.27f}};
    const auto field=evaluateNativeEnvironment(input).clouds;
    require(primary && field && field->objects.size()>primary->objects.size(),"upper decks were not published");
    for(size_t i=0;i<primary->objects.size();++i)
        require(primary->objects[i].centerAndDensity==field->objects[i].centerAndDensity,
                "additional clouds displaced a primary weather object");
    for(const auto& layer:input.additionalCloudLayers)
        require(std::any_of(field->objects.begin(),field->objects.end(),[&](const auto& object){
            return object.centerAndDensity[1]>=layer.baseM && object.centerAndDensity[1]<=layer.topM;
        }),"missing altitude band");
    input.cloudCover=0.f;
    require(bool(evaluateNativeEnvironment(input).clouds),"upper decks require spurious ground cloud");
    input.drawClouds=false;
    require(!evaluateNativeEnvironment(input).clouds,"hidden decks were drawn");
    input.additionalCloudLayers[0].topM=100.f;
    bool rejected=false;
    try { evaluateNativeEnvironment(input); } catch(const std::invalid_argument&) { rejected=true; }
    require(rejected,"inverted altitude band accepted");
}

void verifyCloudBreakout(double utcHours) {
    NativeEnvironmentInput input;
    input.anchor={25.078,121.772,0.,0.};
    input.utcDate={2026,9,26};
    input.utcHours=utcHours;
    input.drawClouds=false;
    input.cloudCover=1.f;
    input.overcast=1.f;
    input.visibilityM=9000.f;
    input.observerHeightM=200.f;
    const auto below=evaluateNativeEnvironment(input);
    input.observerHeightM=input.cloudTopM+150.f;
    const auto above=evaluateNativeEnvironment(input);
    input.cloudCover=0.f;
    input.overcast=0.f;
    const auto open=evaluateNativeEnvironment(input);
    input.observerHeightM=200.f;
    const auto clearBelow=evaluateNativeEnvironment(input);
    require(above.skyCloudTransmission==below.skyCloudTransmission &&
            above.skyCloudTransmission<open.skyCloudTransmission,
        "climbing through the deck changed the full-column ground shadow");
    for(size_t c=0;c<3;++c) {
        require(std::abs(above.skyLight[c]-open.skyLight[c])<=1.e-5f*open.skyLight[c] &&
                std::abs(above.zenithColor[c]-open.zenithColor[c])<=1.e-5f*open.zenithColor[c],
            "the deck beneath the observer still masks the upper sky");
    }
    require(below.zenithColor[2]<.8f*clearBelow.zenithColor[2],
        "regional overcast no longer dims the upper sky below the deck");
    if(utcHours==16.) {
        require(above.moonElevationDegrees>10.f&&above.moonPhase>.90f &&
                above.moonlight[1]<.2f*open.moonlight[1],
            "the moonlit reference or ground moonlight attenuation is invalid");
        NativeVoxelView view;
        applyNativeEnvironment(view,below);
        for(size_t c=0;c<3;++c) {
            const float incident=view.moonlight[c]/view.lunarCloudTransmission;
            require(std::abs(incident-clearBelow.moonlight[c])<1.e-5f*clearBelow.moonlight[c] &&
                    above.lunarCloudTransmission==view.lunarCloudTransmission,
                "moonlight entering the cloud was attenuated by the cloud column twice");
        }
    }
}

void verifyObservedDiscs() {
    // JPL Horizons, airless topocentric observer at (121.772 E, 25.078 N,
    // 0 km), targets 10 / 301, quantities 4,10,13. Diameters in arcseconds.
    struct Sample { int month, day; double utc, sunDiameter, moonDiameter, illuminated; };
    constexpr Sample samples[]{
        {1,2,16.,1950.949,2021.231,.9896762}, {1,3,4.,1951.096,1960.320,.9981167},
        {1,14,16.,1950.254,1749.903,.1530669}, {7,6,4.,1887.134,1842.357,.6804122},
        {9,26,11.2,1913.463,1897.186,.9992736}};
    NativeEnvironmentInput input;
    input.anchor={25.078,121.772,0.,0.};
    input.drawClouds=false;
    input.cloudCover=0.f;
    for(const auto& sample:samples) {
        input.utcDate={2026,sample.month,sample.day};
        input.utcHours=sample.utc;
        const auto state=evaluateNativeEnvironment(input);
        NativeVoxelView view;
        applyNativeEnvironment(view,state);
        constexpr auto diameterArcsec=2.*degrees*3600.;
        require(std::abs(view.sunAngularRadius*diameterArcsec-sample.sunDiameter)<.25 &&
                std::abs(view.moonAngularRadius*diameterArcsec-sample.moonDiameter)<.50 &&
                std::abs(view.moonPhase-sample.illuminated)<.0003,
            "published topocentric apparent disc or lunar phase differs from JPL Horizons");
    }
    // Nearly first quarter and nearly full, both well above the horizon
    // in a dark sky. Quarter Moon has around a tenth of full-Moon flux.
    input.utcDate={2026,1,26}; input.utcHours=11.;
    const auto quarter=evaluateNativeEnvironment(input);
    input.utcDate={2026,2,1}; input.utcHours=14.;
    const auto full=evaluateNativeEnvironment(input);
    auto darkInput=input;
    darkInput.utcDate={2026,4,17}; darkInput.utcHours=11.+52./60.;
    darkInput.cloudCover=darkInput.overcast=0.f;
    const auto dark=evaluateNativeEnvironment(darkInput);
    const auto photopic=[](const NativeVec3& v){return .2126f*v[0]+.7152f*v[1]+.0722f*v[2];};
    const float skyLux=100000.f*std::numbers::pi_v<float>*photopic(dark.skyLight);
    require(dark.moonDirection[1]<0.f && skyLux>.0006f && skyLux<.0009f,
        "clear moonless horizontal illuminance escaped the natural-sky calibration");
    const float relativeFlux=quarter.moonlightBeforeAir[1]/full.moonlightBeforeAir[1];
    require(relativeFlux>.10f&&relativeFlux<.13f,"lunar visible flux no longer follows its photometric phase law");
}

void verifyLunarSurfaceOrientation() {
    // JPL Horizons observer ephemeris, Earth site (121.772 E, 25.078 N,
    // 0 km), target 301, quantities 14 and 15, MOON_ME east longitude.
    struct Sample { int month,day; double utc,observerLon,observerLat,sunLon,sunLat; };
    constexpr Sample samples[]{
        {1,3,16.,3.723262,-5.373272,.188243,-1.301111},
        {1,14,16.,.697972,6.699703,226.556163,-1.140616},
        {7,6,4.,352.050041,-2.503693,283.280893,1.157681},
        {9,27,11.2,356.094368,-4.063744,345.824232,-.898191}};
    NativeEnvironmentInput input;
    input.anchor={25.078,121.772,0.,0.};
    input.drawClouds=false;
    for(const auto& s:samples) {
        input.utcDate={2026,s.month,s.day};input.utcHours=s.utc;
        NativeVoxelView view;
        applyNativeEnvironment(view,evaluateNativeEnvironment(input));
        const auto& prime=view.lunarSurface.primeMeridian;
        const auto& pole=view.lunarSurface.northPole;
        const NativeVec3 east{pole[1]*prime[2]-pole[2]*prime[1],pole[2]*prime[0]-pole[0]*prime[2],
                              pole[0]*prime[1]-pole[1]*prime[0]};
        const auto check=[&](const NativeVec3& ray,double lon,double lat) {
            const auto dot=[&](const NativeVec3& v){return double(ray[0])*v[0]+double(ray[1])*v[1]+double(ray[2])*v[2];};
            const double x=dot(prime),y=dot(east);
            require(std::abs(std::remainder(degrees*std::atan2(y,x)-lon,360.))<.14 &&
                    std::abs(degrees*std::atan2(dot(pole),std::hypot(x,y))-lat)<.14,
                "lunar body-fixed observer or subsolar coordinates differ from JPL Horizons");
        };
        NativeVec3 observer,sun;
        for(size_t i=0;i<3;++i) {
            observer[i]=-view.moonDirection[i];
            sun[i]=view.sunDirection[i]+view.lunarSurface.moonToSunRangeRatio*observer[i];
        }
        check(observer,s.observerLon,s.observerLat);
        check(sun,s.sunLon,s.sunLat);
    }
}

void verifyCelestialExtinction() {
    NativeEnvironmentInput input;
    input.anchor={25.078,121.772,0.,0.};
    input.utcDate={2026,9,29};
    input.utcHours=11.+42./60.;
    input.drawClouds=false;
    input.cloudCover=input.overcast=0.f;
    input.visibilityM=150000.f;
    const auto coast=evaluateNativeEnvironment(input);
    input.observerHeightM=12000.f;
    const auto aloft=evaluateNativeEnvironment(input);
    require(coast.moonElevationDegrees>5.f&&coast.moonElevationDegrees<5.15f&&coast.sunElevationDegrees<-20.f,
        "the low full-Moon extinction witness must be in a dark sky");
    // At 5.07 degrees the Kasten-Young air mass is about 10.2. The
    // blue-minus-red molecular zenith depth is .232; at 12 km about
    // a quarter remains. Gray extinction and lunar horizon gating cancel.
    const auto blueToRedTransmission=[](const NativeEnvironmentState& state) {
        return (state.moonlight[2]/state.moonlightBeforeAir[2])/
               (state.moonlight[0]/state.moonlightBeforeAir[0]);
    };
    require(blueToRedTransmission(coast)>.085f&&blueToRedTransmission(coast)<.105f&&
            blueToRedTransmission(aloft)>.53f&&blueToRedTransmission(aloft)<.59f,
        "low lunar beam must traverse one molecular column at the observer's altitude");
    input.observerHeightM=0.f;
    input.cloudCover=input.overcast=1.f;
    const auto deck=evaluateNativeEnvironment(input);
    NativeVoxelView view;
    applyNativeEnvironment(view,deck);
    require(view.moonlightBeforeAir==coast.moonlightBeforeAir&&view.moonlight==deck.moonlight&&
            deck.lunarCloudTransmission<.2f,"pre-air lunar source changed under the regional cloud deck");
    for(size_t i=0;i<3;++i)require(std::abs(deck.moonlight[i]/coast.moonlight[i]-deck.lunarCloudTransmission)<1.e-5f,
        "the regional cloud deck must attenuate receiver moonlight once");

    input.cloudCover=input.overcast=0.f;
    input.utcDate={2026,9,25};
    input.utcHours=21.+48./60.+46./3600.;
    const auto sunrise=evaluateNativeEnvironment(input);
    input.utcHours+=3./3600.;
    const auto next=evaluateNativeEnvironment(input);
    require(sunrise.sunElevationDegrees<.5f&&next.sunElevationDegrees>.5f,
        "the sunrise samples must straddle half a degree");
    for(size_t i=0;i<3;++i) {
        const auto ratio=next.sunlightBeforeClouds[i]/sunrise.sunlightBeforeClouds[i];
        require(ratio>1.f&&ratio<1.075f,"direct sun jumped at half a degree elevation");
    }
}
}

int main() try {
    // USNO approximate GMST, J2000.0 at 12 h UT1.
    const auto j2000=nativeCelestialFrame({2000,1,1},12.);
    require(std::abs(std::remainder(j2000.greenwichSiderealRadians*degrees-280.4606,360.))<.0001,
        "J2000 Greenwich sidereal angle disagrees with USNO");
    const auto equinox=nativeCelestialFrame({2026,3,20},16.);
    const auto summer=nativeCelestialFrame({2026,6,21},8.);
    const auto winter=nativeCelestialFrame({2026,12,21},21.);
    require(std::abs(declination(equinox))<.15&&declination(summer)>23.40&&declination(winter)<-23.40,
        "annual orbit did not reproduce equinox and solstice solar declination");
    const auto january=nativeCelestialFrame({2026,1,3},12.);
    const auto july=nativeCelestialFrame({2026,7,6},12.);
    require(january.solarIrradianceScale>1.033&&january.solarIrradianceScale<1.035&&
        july.solarIrradianceScale>.966&&july.solarIrradianceScale<.969,
        "solar irradiance did not follow inverse-square orbital distance");
    const auto before=nativeCelestialFrame({2026,12,31},25.);
    const auto after=nativeCelestialFrame({2027,1,1},1.);
    require(before.sunEcefM==after.sunEcefM&&before.moonEcefM==after.moonEcefM,
        "UTC carry changed the physical celestial frame");
    const auto elapsed=nativeCelestialFrame({2027,1,1},7.);
    require(std::abs(std::remainder((elapsed.greenwichSiderealRadians-after.greenwichSiderealRadians)*degrees-
        90.246411,360.))<.0001,"six-hour Earth rotation has the wrong sidereal rate");
    const std::array position{4550000.,2800000.,3120000.};
    const auto restored=after.toEarthFixed(after.toMeanEquatorial(position));
    for(size_t axis=0;axis<position.size();++axis)
        require(std::abs(position[axis]-restored[axis])<1.e-8,"Earth-fixed camera conversion did not round trip");

    NativeEnvironmentInput input;
    input.anchor={25.078,121.772,0.,0.};
    input.planetaryContext=true;
    input.observerHeightM=500.f;
    const auto local=evaluateNativeEnvironment(input);
    input.observerHeightM=350000.f;
    const auto orbital=evaluateNativeEnvironment(input);
    require(local.clouds&&local.planetaryBlend==0.f&&!orbital.clouds&&orbital.planetaryCloud.cover>0.f,
        "altitude did not transition local clouds to planetary weather");
    require(local.surfaceSky&&orbital.surfaceSky,"missing receiver daylight");
    for(size_t endpoint=0;endpoint<2;++endpoint)
        for(size_t c=0;c<3;++c)
            require(std::abs((*local.surfaceSky)[endpoint][c]-(*orbital.surfaceSky)[endpoint][c])<1.e-4f,
                "raising the camera changed the reference diffuse daylight on the same surface");
    auto summerEnvironment=input;
    summerEnvironment.utcDate={2026,6,21};
    summerEnvironment.observerHeightM=350000.f;
    auto winterEnvironment=summerEnvironment;
    winterEnvironment.utcDate={2026,12,21};
    const auto summerClimate=evaluateNativeEnvironment(summerEnvironment);
    const auto winterClimate=evaluateNativeEnvironment(winterEnvironment);
    require(std::abs(summerClimate.planetaryCloud.cover-winterClimate.planetaryCloud.cover)>.001f&&
        std::abs(summerClimate.aerosolDensity-winterClimate.aerosolDensity)>.0001f,
        "orbital seasonal climate did not modulate the planetary cloud and aerosol envelope");
    input.drawClouds=false;
    const auto clear=evaluateNativeEnvironment(input);
    require(clear.planetaryBlend==1.f&&clear.planetaryCloud.cover==0.f,
        "switching off clouds also switched off planetary illumination");

    input.observerHeightM=0.f;
    input.visibilityM=8000.f;
    input.cloudCover=.94f;
    input.overcast=.98f;
    input.precipitation=.70f;
    input.rainMmHour=12.f;
    const auto rainy=evaluateNativeEnvironment(input);
    require(local.diffuseDeckCoverage==0.f&&rainy.diffuseDeckCoverage==1.f,
        "clear and overcast daylight must select the correct shared diffuse source");
    for(size_t c=0;c<3;++c)require(std::abs(rainy.skyLight[c]-
        (rainy.horizonColor[c]+2.f*rainy.zenithColor[c])/3.f)<1.e-6f,
        "under-deck irradiance must preserve the hemispheric daylight energy");
    auto darkInput=input;
    darkInput.utcHours=16.;
    require(evaluateNativeEnvironment(darkInput).diffuseDeckCoverage==0.f,
        "a daytime sky distribution must not illuminate the scene at night");
    const auto greenExtinction=rainy.fogExtinction+13.558e-6f+4.444e-6f*rainy.aerosolDensity;
    require(std::abs(std::exp(-greenExtinction*input.visibilityM)-.02f)<.0001f,
        "authored visual range double-counts atmospheric extinction");
    const auto rainOptics=nativePrecipitationOptics(rainy.fogExtinction,input.rainMmHour,0.f,
        input.cloudBaseM,input.cloudTopM);
    require(rainOptics[0]>0.f&&rainOptics[1]==0.f&&rainOptics[0]<rainy.fogExtinction&&
        rainOptics[2]<input.cloudBaseM&&rainOptics[3]>input.cloudBaseM,
        "rain layer must occupy a fraction of the surface extinction and fade around the cloud base");
    input.rainMmHour=0.f;
    const auto dryLayer=evaluateNativeEnvironment(input);
    require(rainy.fogExtinction==dryLayer.fogExtinction&&rainy.sunlightBeforeClouds[1]<dryLayer.sunlightBeforeClouds[1],
        "precipitation changed horizontal visibility or failed to dim the longer vertical weather path");
    input.snowMmHour=3.f;
    input.snowCover=.8f;
    const auto snowy=evaluateNativeEnvironment(input);
    require(snowy.fogColor[1]>rainy.fogColor[1]&&snowy.fogExtinction==rainy.fogExtinction,
        "ground snow should brighten mist without changing authored visibility");

    verifyAdditionalCloudLayers();
    verifyCloudBreakout(4.);
    verifyCloudBreakout(16.);
    verifyObservedDiscs();
    verifyLunarSurfaceOrientation();
    verifyCelestialExtinction();

    // Sirius in the HYG input. Neighbouring lookups must recover the same
    // point source rather than each carrying their own luminous texel.
    const auto& stars=nativeStarAtlas();
    const double x=101.29/360.*stars.width-.5;
    const double y=(90.+16.72)/180.*stars.height-.5;
    const double cosDec=std::cos(-16.72/degrees);
    for(int iy=int(y);iy<=int(y)+1;++iy)for(int ix=int(x);ix<=int(x)+1;++ix) {
        const auto* record=stars.rgba.data()+4*(size_t(iy)*stars.width+ix);
        const auto dx=(double(record[0])-128.)*(4./127.);
        const auto dy=(double(record[1])-128.)*(4./127.);
        require(std::abs(dx-(x-ix)*cosDec)<.018&&std::abs(dy-(y-iy))<.018&&
                std::abs(8.-10.*record[2]/255.+1.44)<.025,
            "stellar lookup displaced Sirius or altered its catalogue magnitude");
    }

    std::cout<<"USNO GMST epoch, annual sunlight, UTC carry and Earth frame round trip verified\n";
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
