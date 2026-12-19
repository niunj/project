#include <vsgraysim/nature/EnvironmentSystems.h>
#include <vsgraysim/render/NativeEnvironment.h>
#include <vsgraysim/render/NativeEarth.h>
#include <vsgraysim/render/NativeCloud.h>
#include <vsgraysim/render/detail/CelestialOrbit.h>
#include <vsgraysim/render/detail/CloudObjects.h>
#include <vsgraysim/weather/StormLightning.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <stdexcept>

namespace vsgraysim::render {
namespace {
constexpr double rad=std::numbers::pi/180.;
constexpr double astronomicalUnitM=149597870700.;

double dot(const NativeEarthVector& a,const NativeEarthVector& b) {
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}

float smooth(float low,float high,float x) {
    const auto t=std::clamp((x-low)/(high-low),0.f,1.f);
    return t*t*(3.f-2.f*t);
}

NativeVec3 mix(const NativeVec3& a,const NativeVec3& b,float t) {
    return {std::lerp(a[0],b[0],t),std::lerp(a[1],b[1],t),std::lerp(a[2],b[2],t)};
}

NativeVec3 add(const NativeVec3& a,const NativeVec3& b) {
    return {a[0]+b[0],a[1]+b[1],a[2]+b[2]};
}

NativeVec3 scale(const NativeVec3& a,float amount) {
    return {a[0]*amount,a[1]*amount,a[2]*amount};
}

float airMass(float elevation) {
    const float aboveHorizon=std::max(0.f,elevation);
    const auto sine=std::sin(float(rad)*aboveHorizon);
    return 1.f/(sine+.50572f*std::pow(aboveHorizon+6.0799f,-1.6364f));
}

// The local weather authoring remains authoritative on the ground.  At
// orbital altitude the authored weather is too local to cover the visible
// hemisphere, so apply a deliberately low-amplitude seasonal climatology to
// the planetary cloud shell and aerosol column.  This is a visual climate
// envelope, not a replacement for a meteorological field: clear authored
// weather stays clear and the modulation is bounded to avoid inventing
// storms.  The phase follows the solar year and is latitude weighted so the
// transition remains continuous while crossing the terminator.
struct OrbitalSeasonalClimate {
    float cloudScale=1.f;
    float aerosolScale=1.f;
};

OrbitalSeasonalClimate orbitalSeasonalClimate(const NativeEnvironmentInput& input) {
    using namespace std::chrono;
    const year_month_day date{year{input.utcDate[0]},month{unsigned(input.utcDate[1])},day{unsigned(input.utcDate[2])}};
    const auto dayIndex=static_cast<float>((sys_days{date}-sys_days{year{input.utcDate[0]}/January/1}).count());
    constexpr float yearDays=365.2425f;
    constexpr float tau=2.f*std::numbers::pi_v<float>;
    // Maximum warm-season signal around the June solstice.  The small
    // latitude term prevents a visible step at the equator and keeps polar
    // seasonal contrast from becoming an artificial cloud mask.
    const float solarPhase=tau*(dayIndex-172.f)/yearDays;
    const float latitude=std::abs(float(input.anchor[0])*float(rad));
    const float latitudeWeight=.22f+.78f*std::sin(std::min(latitude,float(std::numbers::pi_v<double>/2.)));
    const float seasonal=std::cos(solarPhase)*latitudeWeight;
    return {1.f+.10f*seasonal,1.f+.08f*seasonal};
}

}

NativeCelestialFrame nativeCelestialFrame(const std::array<int,3>& utcDate,double utcHours) {
    using namespace std::chrono;
    if(utcDate[0]<1||utcDate[0]>9999||utcDate[1]<1||utcDate[1]>12||
       utcDate[2]<1||utcDate[2]>31||!std::isfinite(utcHours)||std::abs(utcHours)>1.e8)
        throw std::invalid_argument("invalid native environment UTC");
    const year_month_day date{year{utcDate[0]},month{unsigned(utcDate[1])},day{unsigned(utcDate[2])}};
    if(!date.ok())throw std::invalid_argument("invalid native environment civil date");
    const auto shift=static_cast<long long>(std::floor(utcHours/24.));
    const auto dateDays=sys_days{date}+days{shift};
    const double hour=utcHours-24.*shift;
    const auto orbit=detail::celestialOrbit(dateDays.time_since_epoch().count(),hour);
    const auto ratio=astronomicalUnitM/std::hypot(orbit.sunEcef[0],orbit.sunEcef[1],orbit.sunEcef[2]);
    const double j2000Days=(dateDays-sys_days{year{2000}/January/1}).count()+(hour-12.)/24.;
    return {orbit.greenwichSiderealRadians,orbit.sunEcef,orbit.moonEcef,ratio*ratio,j2000Days};
}

std::array<double,3> NativeCelestialFrame::toEarthFixed(const std::array<double,3>& position) const {
    const auto sine=std::sin(greenwichSiderealRadians),cosine=std::cos(greenwichSiderealRadians);
    return {position[0]*cosine+position[1]*sine,-position[0]*sine+position[1]*cosine,position[2]};
}

std::array<double,3> NativeCelestialFrame::toMeanEquatorial(const std::array<double,3>& position) const {
    const auto sine=std::sin(greenwichSiderealRadians),cosine=std::cos(greenwichSiderealRadians);
    return {position[0]*cosine-position[1]*sine,position[0]*sine+position[1]*cosine,position[2]};
}

namespace {
NativeLunarSurfaceFrame lunarSurfaceFrame(const NativeCelestialFrame& orbit,const NativeEarthChart& chart,
                                          double moonRange,double sunRange) {
    // IAU WGCCRE 2009, NASA NAIF pck00011.tpc: BODY301 orientation, BODY3
    // fundamental arguments. UTC proxies ephemeris time here (about 0.01
    // degree of lunar rotation in the modern epoch, below one atlas texel).
    const double d=orbit.daysSinceJ2000-moonRange/(299792458.*86400.);
    const double t=d/36525.;
    struct PeriodicTerm { double angle,dailyRate,rightAscension,declination,meridian; };
    constexpr PeriodicTerm terms[]{
        {125.045,-.0529921,-3.8787,1.5419,3.5610}, {250.089,-.1059842,-.1204,.0239,.1208},
        {260.008,13.0120009,.0700,-.0278,-.0642}, {176.625,13.3407154,-.0172,.0068,.0158},
        {357.529,.9856003,0,0,.0252}, {311.589,26.4057084,.0072,-.0029,-.0066},
        {134.963,13.0649930,0,.0009,-.0047}, {276.617,.3287146,0,0,-.0046},
        {34.226,1.7484877,0,0,.0028}, {15.134,-.1589763,-.0052,.0008,.0052},
        {119.743,.0036096,0,0,.0040}, {239.961,.1643573,0,0,.0019},
        {25.053,12.9590088,.0043,-.0009,-.0044}};
    double ra=269.9949+.0031*t,dec=66.5392+.0130*t;
    double w=38.3213+13.17635815*d-1.4e-12*d*d;
    for(const auto& term:terms) {
        const double a=rad*std::remainder(term.angle+term.dailyRate*d,360.);
        const double sine=std::sin(a);
        ra+=term.rightAscension*sine;
        dec+=term.declination*std::cos(a);
        w+=term.meridian*sine;
    }
    const double ca=std::cos(ra*rad),sa=std::sin(ra*rad),cd=std::cos(dec*rad),sd=std::sin(dec*rad);
    const double cw=std::cos(w*rad),sw=std::sin(w*rad);
    const NativeEarthVector pole{ca*cd,sa*cd,sd};
    const NativeEarthVector prime{-sa*cw-ca*sd*sw,ca*cw-sa*sd*sw,cd*sw};

    // The IAU axes above are inertial J2000; this renderer's GMST expects
    // the mean equator of date. Apply J2000 precession before Earth rotation.
    const double arcsec=rad/3600.;
    const double zeta=arcsec*t*(2306.2181+t*(.30188+.017998*t));
    const double z=arcsec*t*(2306.2181+t*(1.09468+.018203*t));
    const double theta=arcsec*t*(2004.3109-t*(.42665+.041833*t));
    const auto toChart=[&](const NativeEarthVector& v) -> NativeVec3 {
        const double x=std::cos(zeta)*v[0]-std::sin(zeta)*v[1],y=std::sin(zeta)*v[0]+std::cos(zeta)*v[1];
        const double p=std::cos(theta)*x-std::sin(theta)*v[2];
        const auto ecef=orbit.toEarthFixed({std::cos(z)*p-std::sin(z)*y,std::sin(z)*p+std::cos(z)*y,
                                           std::sin(theta)*x+std::cos(theta)*v[2]});
        return {float(dot(ecef,chart.east)),float(dot(ecef,chart.up)),float(dot(ecef,chart.south))};
    };
    return {toChart(prime),toChart(pole),float(moonRange/sunRange)};
}

struct LocalBody {
    NativeVec3 direction;
    float elevation,angularRadius;
};

LocalBody localBody(const NativeEarthChart& frame,const NativeEarthVector& position,
                    double heightOffset,double radius) {
    auto direction=frame.toLocal(position);
    direction[1]-=heightOffset;
    const auto distance=std::sqrt(dot(direction,direction));
    if(!(std::isfinite(distance)&&distance>radius))throw std::invalid_argument("invalid environment observer");
    return {{float(direction[0]/distance),float(direction[1]/distance),float(direction[2]/distance)},
        float(std::asin(std::clamp(direction[1]/distance,-1.,1.))/rad),
        float(std::asin(radius/distance))};
}

void validateWeather(const NativeEnvironmentInput& input) {
    const auto fraction=[](float value){return value>=0.f&&value<=1.f;};
    if(!std::isfinite(input.timeSeconds)||!std::isfinite(input.exposure)||input.exposure<=0.f||
       !fraction(input.cloudCover)||!fraction(input.precipitation)||!fraction(input.humidity)||
       !fraction(input.overcast)||!fraction(input.snowCover)||!fraction(input.lightningActivity)||!std::isfinite(input.windSpeedMps)||
       !std::isfinite(input.rainMmHour)||input.rainMmHour<0.f||!std::isfinite(input.snowMmHour)||input.snowMmHour<0.f||
       input.windSpeedMps<0.f||input.windSpeedMps>75.f||!std::isfinite(input.windAzimuthDegrees)||
       !std::isfinite(input.aerosolTurbidity)||input.aerosolTurbidity<=0.f||
       !std::isfinite(input.visibilityM)||input.visibilityM<=0.f||
       !std::isfinite(input.fogHeightM)||input.fogHeightM<=0.f||
       !std::isfinite(input.cloudBaseM)||!std::isfinite(input.cloudTopM)||
       (input.surfaceWetness&&!fraction(*input.surfaceWetness))||
       (input.observerHeightM&&!std::isfinite(*input.observerHeightM))||
       (input.windTravelEastNorthM&&(!std::isfinite((*input.windTravelEastNorthM)[0])||
                                   !std::isfinite((*input.windTravelEastNorthM)[1]))))
        throw std::invalid_argument("invalid native environment weather parameters");
}

std::shared_ptr<NativeCloudView> buildCloudView(const NativeEnvironmentInput& input,
    const NativeEarthChart& chart,bool showRegional,uint32_t layerSeed=0) {
    const bool regional=showRegional && input.cloudCover>0.f && input.cloudTopM>input.cloudBaseM;
    if(!input.drawClouds || (!regional && !input.hasPublishedCloud))return {};
    const auto chartAtSeaLevel=nativeEarthChart({input.anchor[0],input.anchor[1],0.,0.});
    const auto negative=[](const NativeEarthVector& value){return NativeEarthVector{-value[0],-value[1],-value[2]};};
    const auto vectorInChart=[&](const NativeEarthVector& value) {
        return NativeVec3{float(dot(value,chart.east)),float(dot(value,chart.up)),float(dot(value,chart.south))};
    };
    const auto origin=chart.toLocal(chartAtSeaLevel.origin);
    const auto windAngle=std::remainder(double(input.windAzimuthDegrees),360.)*rad;
    const std::array wind{float(input.windSpeedMps*std::sin(windAngle)),float(input.windSpeedMps*std::cos(windAngle))};
    const auto seed=uint32_t(std::llround(std::abs(chartAtSeaLevel.origin[0])+3.*std::abs(chartAtSeaLevel.origin[1])))|1u;
    const float deck=input.authoredOvercast?smooth(.29f,.85f,input.overcast)*smooth(.30f,.78f,input.cloudCover):0.f;
    // Saturate the last fraction of the transition. A nearly complete deck
    // should not evaluate both density kernels at every ray sample to retain
    // an imperceptible remnant of the old cumulus.
    const float stratiform=std::min(1.f,deck/.988f);
    const float rain=smooth(0.f,32.f,input.rainMmHour),snow=smooth(0.f,6.f,input.snowMmHour);
    const auto windTravel=input.windTravelEastNorthM.value_or(std::array{input.timeSeconds*wind[0],input.timeSeconds*wind[1]});
    auto output=std::make_shared<NativeCloudView>();
    output->origin={float(origin[0]),float(origin[1]),float(origin[2])};
    output->east=vectorInChart(chartAtSeaLevel.east);
    output->up=vectorInChart(chartAtSeaLevel.up);
    output->north=vectorInChart(negative(chartAtSeaLevel.south));
    output->wind={wind[0],0.f,wind[1]};
    if(!regional)return output;
    const auto placements=detail::makeCloudObjects({input.timeSeconds,input.cloudCover,input.cloudBaseM,input.cloudTopM,
        wind,seed^layerSeed,input.authoredOvercast?input.overcast:-1.f,input.overcast>=.5f,stratiform,rain,snow,windTravel});
    output->objects.reserve(placements.count);
    // Render profiles follow the authored envelope. Shallow fair-weather
    // cumulus share a condensation base, while a high, dry layer is stretched
    // horizontally by upper-level wind. This never inserts a second layer
    // above the authored top or changes the equipment weather field.
    const float layerDepth=input.cloudTopM-input.cloudBaseM;
    const float fair=(1.f-smooth(.12f,.40f,input.overcast))*
        (1.f-std::max(rain,snow));
    const float development=smooth(700.f,2100.f,layerDepth);
    const float highDry=fair*smooth(5000.f,5600.f,input.cloudBaseM);
    // Deep, dry stratocumulus can have embedded updrafts. A saturated
    // nimbostratus sheet and a high ice layer use their own profiles.
    const float deckDevelopment=development*(1.f-smooth(.84f,.99f,input.overcast))*
        (1.f-smooth(0.f,5.f,input.rainMmHour))*(1.f-smooth(0.f,1.2f,input.snowMmHour))*
        (1.f-smooth(3900.f,5300.f,input.cloudBaseM));
    const nature::SkyConditions synoptic{.cloudCover=input.cloudCover,.overcast=input.overcast,
        .humidity=input.humidity,.windMps=input.windSpeedMps,.rain=input.rainMmHour,.snow=input.snowMmHour,
        .baseM=input.cloudBaseM,.topM=input.cloudTopM};
    const float phase=2.f*std::numbers::pi_v<float>*detail::cloudObjectRandom(seed^layerSeed);
    output->regionalCover=input.cloudCover;
    output->frontPhase=phase;
    for(uint32_t i=0;i<placements.count;++i) {
        const auto& cloud=placements.objects[i];
        if(cloud.centerAndDensity[3]<=0.f)continue;
        NativeCloudObject object{cloud.centerAndDensity,cloud.radiiAndReach,cloud.shape,cloud.ageSeconds,cloud.stratiform};
        if(fair>0.f&&cloud.stratiform<1.f) {
            const float strength=fair*(1.f-cloud.stratiform);
            auto& centre=object.centerAndDensity;
            auto& radii=object.radiiAndReach;
            const float base=std::max(input.cloudBaseM,centre[1]-.82f*radii[1]);
            const float tower=development*smooth(.32f,.82f,object.shape[2]);
            const float halfHeight=std::min(std::lerp(radii[1],radii[1]*std::lerp(.70f,1.28f,tower),strength),
                std::max(1.f,(input.cloudTopM-base)/2.80f));
            centre[1]=base+.82f*halfHeight;
            radii[1]=halfHeight;
            radii[0]*=1.f+strength*(.08f-.17f*tower);
            radii[2]*=1.f+strength*(.13f-.25f*tower);
            if(highDry>0.f) {
                const float ice=highDry*(1.f-cloud.stratiform);
                const float span=std::lerp(1.55f,2.35f,smooth(2.f,19.f,input.windSpeedMps));
                // Retain stable object IDs and use the same tracked wind.
                // Scale the extinction with shape so a thin ice stream
                // does not turn into another opaque water-droplet deck.
                centre[1]=std::lerp(centre[1],input.cloudBaseM+layerDepth*(.28f+.43f*object.shape[3]),ice);
                centre[3]*=std::lerp(1.f,.53f,ice);
                radii[0]*=std::lerp(1.f,span,ice);
                radii[1]=std::lerp(radii[1],std::clamp(.075f*layerDepth+36.f*object.shape[2],58.f,180.f),ice);
                radii[2]*=std::lerp(1.f,.65f,ice);
            }
            radii[3]=2.40f*std::max(radii[0],radii[2]);
        }
        const float updraft=deckDevelopment*smooth(.62f,.98f,cloud.stratiform)*
            smooth(.62f,.93f,object.shape[2]);
        if(updraft>0.f) {
            auto& centre=object.centerAndDensity;
            auto& radii=object.radiiAndReach;
            const float base=centre[1]-.82f*radii[1];
            // A partly morphed object can still contain a cumulus lobe up
            // to +1.90 local Y. Bound that complete shape below the authored
            // ceiling and grow upward from the existing condensation base.
            const float headroom=(input.cloudTopM-base)/2.72f-radii[1];
            const float lift=updraft*std::max(0.f,headroom);
            radii[1]+=lift;
            centre[1]+=.82f*lift;
        }
        if(!input.hasPublishedCloud) {
            nature::CloudRuntime::developBank(object.centerAndDensity,object.radiiAndReach,object.shape,
                input.cloudTopM,input.windSpeedMps,deckDevelopment*(1.f-object.stratiform)*(1.f-highDry));
            nature::CloudRuntime::organizeBank(object.centerAndDensity,object.radiiAndReach,synoptic,
                wind,windTravel,phase,(1.f-object.stratiform)*(1.f-highDry));
        }
        output->objects.push_back(object);
    }
    if(input.lightningActivity>0.f) {
        const auto core=weather::stormCoreEastNorth(input.anchor[0],input.anchor[1]);
        const float depth=input.cloudTopM-input.cloudBaseM;
        const float maturity=input.lightningActivity;
        const float direction=float(windAngle);
        const auto age=float(std::remainder(input.timeSeconds,4096.));
        const auto append=[&](std::array<float,4> centre,float width,float height,float length,float id) {
            output->objects.push_back({centre,{width,height,length,2.4f*std::max(width,length)},
                {std::sin(direction),std::cos(direction),id,.8831f},age});
        };
        // A tall updraft and a downwind anvil persist across individual
        // discharges. Their optical density follows the weather transition.
        append({core[0],input.cloudBaseM+.33f*depth,core[1],.19f*maturity},
            1550.f,.34f*depth,1320.f,.2093f);
        const float spread=1250.f*maturity;
        append({core[0]+spread*std::sin(direction),input.cloudBaseM+.75f*depth,
                core[1]+spread*std::cos(direction),.11f*maturity},
            2450.f,.115f*depth,1780.f,.5437f);
    }
    return output;
}

NativeLightningFlash evaluateLightning(const NativeEnvironmentInput& input,const NativeEarthChart& chart) {
    if(!input.drawClouds||input.cloudCover<=0.f||input.lightningActivity<=0.f)return {};
    const auto slot=weather::stormFlashSlot(input.timeSeconds);
    const auto event=weather::stormLightning(slot,input.anchor[0],input.anchor[1],
        input.lightningActivity,input.cloudBaseM);
    if(!event)return {};
    const auto intensity=weather::stormFlashRadiance(*event,input.timeSeconds);
    if(intensity<=0.f)return {};
    const auto sourceChart=nativeEarthChart({input.anchor[0],input.anchor[1],0.,0.});
    const auto convert=[&](float east,float altitude,float north) {
        const auto p=chart.toLocal(sourceChart.toEcef({east,altitude,-north}));
        return NativeVec3{float(p[0]),float(p[1]),float(p[2])};
    };
    const float top=input.cloudBaseM+.12f*(input.cloudTopM-input.cloudBaseM);
    const float lean=180.f*(weather::stormRandom(event->seed+9u)-.5f);
    return {convert(event->eastM+lean,.13f*event->baseM,event->northM),
        convert(event->eastM,top,event->northM),intensity,event->seed};
}
}

std::array<float,4> nativePrecipitationOptics(float visibilityExtinction,float rainMmHour,float snowMmHour,
                                              float cloudBaseM,float cloudTopM) {
    // Divide the existing surface visibility budget between suspended haze
    // and falling hydrometeors. Rate-to-extinction curves are approximate;
    // flakes have more extinction per unit water equivalent than drops.
    const float rain=3.7e-5f*std::pow(std::max(0.f,rainMmHour),.73f);
    const float snow=4.4e-4f*std::pow(std::max(0.f,snowMmHour),.79f);
    const float requested=rain+snow;
    if(requested<=0.f||visibilityExtinction<=0.f)return {};
    const float layerShare=std::lerp(.70f,.52f,snow/requested);
    const float fraction=std::min(1.f,layerShare*visibilityExtinction/requested);
    const float base=std::clamp(cloudBaseM,100.f,6500.f);
    const float thickness=std::max(120.f,cloudTopM-cloudBaseM);
    const float start=std::max(45.f,.74f*base);
    const float end=base+std::clamp(.18f*thickness,90.f,740.f);
    return {rain*fraction,snow*fraction,start,end};
}

NativeEnvironmentState evaluateNativeEnvironment(const NativeEnvironmentInput& input) {
    validateWeather(input);
    const auto orbit=nativeCelestialFrame(input.utcDate,input.utcHours);
    const auto chart=nativeEarthChart(input.anchor);
    const auto observerHeight=input.observerHeightM?double(*input.observerHeightM):input.anchor[2];
    const auto extraHeight=observerHeight-input.anchor[2];
    const auto sun=localBody(chart,orbit.sunEcefM,extraHeight,695700000.);
    const auto moon=localBody(chart,orbit.moonEcefM,extraHeight,1737400.);
    NativeEarthVector moonToSun,moonToEye=chart.toEcef({0.,extraHeight,0.});
    for(size_t axis=0;axis<3;++axis) {
        moonToSun[axis]=orbit.sunEcefM[axis]-orbit.moonEcefM[axis];
        moonToEye[axis]-=orbit.moonEcefM[axis];
    }
    const auto sunRangeSquared=dot(moonToSun,moonToSun),eyeRangeSquared=dot(moonToEye,moonToEye);
    const auto phaseCosine=std::clamp(dot(moonToSun,moonToEye)/std::sqrt(sunRangeSquared*eyeRangeSquared),-1.,1.);

    NativeEnvironmentState state;
    state.sunDirection=sun.direction;
    state.moonDirection=moon.direction;
    state.sunElevationDegrees=sun.elevation;
    state.moonElevationDegrees=moon.elevation;
    state.sunAngularRadius=sun.angularRadius;
    state.moonAngularRadius=moon.angularRadius;
    state.moonPhase=float(.5*(1.+phaseCosine));
    state.lunarSurface=lunarSurfaceFrame(orbit,chart,std::sqrt(eyeRangeSquared),695700000./std::sin(sun.angularRadius));
    state.greenwichSiderealRadians=orbit.greenwichSiderealRadians;
    state.solarIrradianceScale=float(orbit.solarIrradianceScale);
    state.exposure=input.exposure;

    const auto solidCloud=std::lerp(input.cloudCover,1.f,.8f*input.overcast);
    const auto haze=std::clamp(1.f-input.visibilityM/40000.f,0.f,1.f);
    const auto day=smooth(-2.f,6.f,sun.elevation);
    const auto twilight=smooth(-15.f,8.f,sun.elevation);
    const auto lowSun=1.f-smooth(-2.f,14.f,sun.elevation);
    const auto altitude=float(std::max(0.,observerHeight));
    // Fade out the tangent-chart weather before it becomes visibly flat.
    // Orbital ground lighting uses each hit's local zenith and solar angle.
    if(input.planetaryContext)state.planetaryBlend=smooth(14000.f,65000.f,altitude);
    const auto rayleighDensity=std::exp(-altitude/8500.f);
    const auto aerosolDensity=std::exp(-altitude/1200.f);
    const auto seasonalClimate=orbitalSeasonalClimate(input);
    state.aerosolDensity=std::clamp(input.aerosolTurbidity*(1.f+.60f*input.humidity)*
        (1.f+std::min(input.windSpeedMps/80.f,.35f))*
        std::lerp(1.f,seasonalClimate.aerosolScale,state.planetaryBlend),.35f,8.f);
    // Treat the unresolvable continuous layer independently of the daylight
    // sky distribution. A closed rain deck can obscure either celestial body.
    const float cloudThickness=std::max(0.f,input.cloudTopM-input.cloudBaseM);
    const float closed=cloudThickness>0.f?smooth(.38f,.93f,input.overcast)*smooth(.40f,.91f,input.cloudCover):0.f;
    // Effective bulk extinction (m^-1). Local cloud objects retain their own
    // densities. The precipitation rates describe the deck's development;
    // attenuation by drops and flakes below it remains a separate air column.
    const float deckExtinction=.010f+.012f*smooth(0.f,12.f,input.rainMmHour)+.006f*smooth(0.f,4.f,input.snowMmHour);
    state.regionalCloudDeck={closed,deckExtinction*cloudThickness};
    const auto cloudTransmission=[&](float elevation,float brokenSky) {
        const float continuous=std::exp(-state.regionalCloudDeck[1]*airMass(elevation));
        return std::max(1.e-6f,std::lerp(brokenSky,continuous,closed));
    };
    state.skyCloudTransmission=cloudTransmission(sun.elevation,1.f-.87f*solidCloud*solidCloud);
    const auto aerosolDepth=.005333f*state.aerosolDensity*aerosolDensity;
    const auto column=airMass(sun.elevation);
    // The authored visibility is the total horizontal contrast range at a
    // two-percent threshold. Molecular and aerosol extinction already consume
    // part of that budget (reference green wavelength, in inverse metres).
    constexpr float rayleighGreen=13.558e-6f,mieExtinction=4.444e-6f;
    state.fogExtinction=std::max(0.f,3.912f/std::max(10.f,input.visibilityM)-
        rayleighGreen-mieExtinction*state.aerosolDensity);
    state.fogHeightM=input.fogHeightM;
    constexpr NativeVec3 rayleigh{.0493f,.1152f,.2814f};
    const auto weatherOptics=nativePrecipitationOptics(state.fogExtinction,input.rainMmHour,input.snowMmHour,
        input.cloudBaseM,input.cloudTopM);
    const auto precipitationExtinction=weatherOptics[0]+weatherOptics[1];
    const auto fogDepth=(state.fogExtinction-precipitationExtinction)*input.fogHeightM*
        std::exp(-altitude/input.fogHeightM);
    const float shoulder=weatherOptics[3]-weatherOptics[2];
    float weatherDepth=0.f;
    if(shoulder>0.f&&altitude<weatherOptics[3]) {
        const float remaining=std::min(shoulder,weatherOptics[3]-altitude);
        weatherDepth=precipitationExtinction*(std::max(0.f,weatherOptics[2]-altitude)+
            .5f*remaining*remaining/shoulder);
    }
    const auto direct=1.15f*state.solarIrradianceScale*day*
        std::exp(-column*(fogDepth+weatherDepth));
    // Sample the same spherical dry-air columns as the native sky shader.
    // Only weather uses the authored air mass. Retain the solar disk fade
    // across the geometric horizon, including the sub-horizon twilight.
    constexpr NativeVec3 ozone{.650e-6f,1.881e-6f,.085e-6f};
    const auto path=nature::AtmosphereRuntime::earth().upward(altitude,
        std::sin(sun.elevation*std::numbers::pi_v<float>/180.f));
    for(size_t i=0;i<3;++i) {
        const float depth=rayleigh[i]*path[0]/8500.f+mieExtinction*state.aerosolDensity*path[1]+ozone[i]*path[2];
        state.sunlightBeforeClouds[i]=direct*std::exp(-depth);
        state.sunlight[i]=state.sunlightBeforeClouds[i]*state.skyCloudTransmission;
    }

    const auto night=1.f-smooth(-8.f,3.f,sun.elevation);
    const auto moonUp=smooth(-2.f,6.f,moon.elevation);
    // Integrated visual brightness relative to full Moon at mean distance.
    // Krisciunas & Schaefer (1991), eq. 9, phase angle in degrees. The
    // apparent illuminated area is separate from the photometric phase law.
    const double phaseAngle=std::acos(phaseCosine)/rad;
    const double magnitudeLoss=.026*phaseAngle+4.e-9*std::pow(phaseAngle,4.);
    constexpr double meanMoonRangeM=384400000.;
    const double lunarFlux=std::pow(10.,-.4*magnitudeLoss)*(meanMoonRangeM*meanMoonRangeM/eyeRangeSquared)*
        (astronomicalUnitM*astronomicalUnitM/sunRangeSquared);
    // Integrate the same Lommel-Seeliger/Lambert mixture used by the lunar
    // shader. Convert the photometric flux to surface brightness once, before
    // weather or exposure. The apparent area already accounts for distance.
    const double alpha=phaseAngle*rad;
    const double half=std::clamp(.5*alpha,1.e-6,.5*std::numbers::pi-1.e-6);
    const double ls=1.-std::sin(half)*std::tan(half)*std::log(1./std::tan(.5*half));
    const double lambert=(std::sin(alpha)+(std::numbers::pi-alpha)*std::cos(alpha))/std::numbers::pi;
    const double discPhase=(.76*ls+.16*lambert)/.92;
    const double projectedArea=std::numbers::pi*std::pow(std::sin(moon.angularRadius),2);
    // .203 is the projected mean of this linear LRO atlas at full phase,
    // weighted by the shader's scattering law. A dark crescent stays bounded.
    state.lunarDiscRadianceScale=float(2.5e-6*lunarFlux/(projectedArea*.203*std::max(.002,discPhase)));
    // The Moon reflects sunlight with a slightly warm broad-band spectrum.
    // Extinction belongs to each receiver's path, just as for the solar beam.
    state.moonlightBeforeAir=scale({1.09f,.987f,.86f},2.5e-6f*float(lunarFlux));
    NativeVec3 lunarRadiance{};
    const auto lunarColumn=airMass(moon.elevation);
    for(size_t i=0;i<3;++i) {
        const float depth=rayleigh[i]*rayleighDensity+aerosolDepth+fogDepth+weatherDepth;
        lunarRadiance[i]=state.moonlightBeforeAir[i]*moonUp*night*std::exp(-lunarColumn*depth);
    }
    state.lunarCloudTransmission=cloudTransmission(moon.elevation,1.f-.86f*solidCloud);
    state.moonlight=scale(lunarRadiance,state.lunarCloudTransmission);

    // The standalone view needs a bounded sky approximation when a live HDR
    // sky capture is unavailable. All values are in scene-linear light.
    // Gradient light supplies only the multiply scattered component. The
    // direct single-scattered warm band is evaluated in the view direction.
    const auto clearZenith=mix({.20f,.42f,.72f},{.082f,.126f,.285f},lowSun);
    const auto clearHorizon=mix({.72f,.78f,.84f},{.39f,.27f,.34f},lowSun);
    const auto skyAt=[&](float underDeck,float rayDensity,float localHaze) {
        // Only the part of the regional deck above this observer can mask
        // the upper hemisphere. Keep the full column for ground illumination.
        const float overheadCover=solidCloud*underDeck;
        const auto skyMoon=scale(lunarRadiance,1.f-.86f*overheadCover);
        const float rainVeil=underDeck*smooth(3.e-5f,4.e-4f,weatherOptics[0]);
        const float snowVeil=underDeck*smooth(8.e-5f,1.5e-3f,weatherOptics[1]);
        const float cloudGrey=std::clamp(.67f*overheadCover+.44f*localHaze+.11f*rainVeil+.14f*snowVeil,0.f,1.f);
        const float ceilingStrength=std::lerp(1.f,.46f,overheadCover*overheadCover);
        const float wetSky=std::lerp(1.f,.70f,rainVeil)*std::lerp(1.f,.89f,snowVeil);
        const float skyStrength=ceilingStrength*wetSky;
        const auto upperCeiling=mix(NativeVec3{.39f,.44f,.50f},{.51f,.55f,.59f},snowVeil);
        const auto lowerCeiling=mix(NativeVec3{.61f,.66f,.72f},{.64f,.68f,.72f},snowVeil);
        // The diffuse horizon can receive light from an illuminated snowpack.
        // It vanishes above the ceiling and under a dark night sky.
        const float snowBounce=.054f*underDeck*twilight*smooth(.04f,.75f,input.snowCover)*solidCloud;
        const auto upper=scale(mix(clearZenith,upperCeiling,cloudGrey),rayDensity*twilight*skyStrength);
        const auto lower=add(scale(mix(clearHorizon,lowerCeiling,cloudGrey),
            rayDensity*twilight*skyStrength),scale({.83f,.88f,.93f},snowBounce));
        // Clear, naturally dark sky: 0.8 millilux horizontal (Jechow et al.).
        // Daylight calibration is approximately 100 klx per unit irradiance.
        // The diffuse receiver consumes E/pi, while moonlight carries beam-normal E.
        constexpr float darkSkyMean=.0008f/(100000.f*std::numbers::pi_v<float>);
        const NativeVec3 nightTint{.75f,1.04f,1.34f}; // photopic Y approximately 1
        const auto starlight=scale(nightTint,darkSkyMean*night*(1.f-.75f*overheadCover));
        // Clear-night diffuse moonlight is about one quarter of direct horizontal
        // illuminance. Do not apply the beam-normal flux as an ambient radiance.
        const float lunarSkyWeight=.25f*std::max(0.f,state.moonDirection[1])/std::numbers::pi_v<float>;
        const auto skyMoonMean=scale(skyMoon,lunarSkyWeight);
        const auto zenith=add(upper,add(starlight,skyMoonMean));
        const auto horizon=add(lower,add(starlight,skyMoonMean));
        auto sky=add(add(scale(lower,.35f),scale(upper,.15f)),
            add(starlight,skyMoonMean));
        // The unresolved overcast sky is described by a linear angular radiance
        // field. Its cosine-weighted hemispherical mean (E/pi) is consumed by
        // surfaces, water and the atmospheric source function in identical units.
        // Keep the directional shape separate from this quantity: the daylight
        // overcast profile L(mu) = (E/pi) * 3/7 * (1+2*mu) integrates back to E.
        const auto deckMean=mix(horizon,zenith,2.f/3.f);
        sky=mix(sky,deckMean,state.diffuseDeckCoverage*underDeck);
        // Diffuse light in mist follows the weather's sky and a contribution from
        // the ground. This keeps dense rain subdued and lets snow cover return
        // some light to the near-ground air.
        const auto mistLight=scale(mix(horizon,zenith,.36f),.83f+.18f*snowVeil);
        const auto fog=mix(horizon,mistLight,haze);
        return std::array{sky,horizon,zenith,fog};
    };
    state.diffuseDeckCoverage=day*closed;
    const float underDeck=1.f-smooth(input.cloudBaseM,std::max(input.cloudBaseM+100.f,input.cloudTopM),altitude);
    const auto localSky=skyAt(underDeck,rayleighDensity,haze*std::exp(-altitude/std::max(1.f,input.fogHeightM)));
    state.skyLight=localSky[0];
    state.horizonColor=localSky[1];
    state.zenithColor=localSky[2];
    state.fogColor=localSky[3];
    // Unit-density diffuse daylight below and above the deck. Evaluate the
    // receiver's molecular column in the shader independently of the camera.
    if(day>0.f)state.surfaceSky=std::array{skyAt(1.f,1.f,haze)[0],skyAt(0.f,1.f,0.f)[0]};
    state.surfaceWetness=input.surfaceWetness.value_or(std::clamp(
        input.precipitation*.91f+.18f*smooth(.89f,1.f,input.humidity),0.f,1.f));
    state.snowCover=input.snowCover;

    const auto heading=std::remainder(input.anchor[3],360.)*rad;
    const auto windAzimuth=std::remainder(double(input.windAzimuthDegrees),360.)*rad;
    const auto localWind=windAzimuth-heading;
    state.windVelocityMps={float(input.windSpeedMps*std::sin(localWind)),0.f,
                           float(-input.windSpeedMps*std::cos(localWind))};
    const auto travel=input.windTravelEastNorthM.value_or(std::array{
        input.timeSeconds*input.windSpeedMps*std::sin(windAzimuth),
        input.timeSeconds*input.windSpeedMps*std::cos(windAzimuth)});
    if(!std::isfinite(travel[0])||!std::isfinite(travel[1]))
        throw std::invalid_argument("native environment wind travel overflow");
    state.windTravelM={std::cos(heading)*travel[0]-std::sin(heading)*travel[1],0.,
                       -std::sin(heading)*travel[0]-std::cos(heading)*travel[1]};
    if(state.planetaryBlend>0.f&&input.drawClouds&&input.cloudTopM>input.cloudBaseM) {
        constexpr double earthRadiusM=6378137.;
        const float orbitalCloud=std::clamp(solidCloud*std::lerp(1.f,seasonalClimate.cloudScale,state.planetaryBlend),0.f,1.f);
        state.planetaryCloud={orbitalCloud,std::max(0.f,input.cloudBaseM),input.cloudTopM,
            {float(std::remainder(travel[0]/earthRadiusM,2.*std::numbers::pi)),
             float(std::remainder(travel[1]/earthRadiusM,2.*std::numbers::pi))}};
    }
    // Fallback visual sea state without an authored ocean spectrum.
    const auto wind=std::min(input.windSpeedMps,28.f);
    constexpr float gravity=9.80665f;
    state.significantWaveHeightM=.21f*wind*wind/gravity;
    state.peakWavePeriodSeconds=wind/(.13f*gravity);
    state.dominantWaveLengthM=gravity*state.peakWavePeriodSeconds*state.peakWavePeriodSeconds/
        (2.f*std::numbers::pi_v<float>);
    state.waterRoughness=std::clamp(.04f+.014f*wind,.04f,.45f);
    const bool regional=state.planetaryBlend<1.f;
    auto clouds=buildCloudView(input,chart,regional);
    uint32_t layerSeed=0;
    for(const auto& layer:input.additionalCloudLayers) {
        if(!std::isfinite(layer.baseM)||!std::isfinite(layer.topM)||!std::isfinite(layer.cover)||
           layer.baseM<0.f||layer.topM<=layer.baseM||layer.cover<0.f||layer.cover>1.f)
            throw std::invalid_argument("invalid additional cloud layer");
        layerSeed+=0x9e3779b9u;
        if(!regional||!input.drawClouds||layer.cover==0.f)continue;
        auto deck=input;
        deck.cloudBaseM=layer.baseM;
        deck.cloudTopM=layer.topM;
        deck.cloudCover=layer.cover;
        deck.additionalCloudLayers.clear();
        deck.overcast=deck.rainMmHour=deck.snowMmHour=deck.lightningActivity=0.f;
        deck.authoredOvercast=true;
        deck.hasPublishedCloud=false;
        auto upper=buildCloudView(deck,chart,true,layerSeed);
        if(!clouds)clouds=std::move(upper);
        else clouds->objects.insert(clouds->objects.end(),upper->objects.begin(),upper->objects.end());
    }
    state.clouds=std::move(clouds);
    state.lightning=evaluateLightning(input,chart);
    return state;
}

void applyNativeEnvironment(NativeVoxelView& view,const NativeEnvironmentState& state) {
    view.sunDirection=state.sunDirection;
    view.sunlight=state.sunlight;
    view.sunlightBeforeClouds=state.sunlightBeforeClouds;
    view.moonlightBeforeAir=state.moonlightBeforeAir;
    view.skyLight=state.skyLight;
    view.surfaceSky=state.surfaceSky;
    view.exposure=state.exposure;
    view.skyHorizon=state.horizonColor;view.skyZenith=state.zenithColor;view.fogColor=state.fogColor;
    view.moonDirection=state.moonDirection;view.moonlight=state.moonlight;
    view.lunarCloudTransmission=state.lunarCloudTransmission;
    view.fogExtinction=state.fogExtinction;view.fogHeightM=state.fogHeightM;view.moonPhase=state.moonPhase;
    view.sunAngularRadius=state.sunAngularRadius;view.moonAngularRadius=state.moonAngularRadius;
    view.lunarDiscRadianceScale=state.lunarDiscRadianceScale;
    view.lunarSurface=state.lunarSurface;
    view.greenwichSiderealRadians=state.greenwichSiderealRadians;
    view.solarIrradianceScale=state.solarIrradianceScale;
    view.planetaryBlend=state.planetaryBlend;
    view.planetaryCloud=state.planetaryCloud;
    view.aerosolDensity=state.aerosolDensity;view.skyCloudTransmission=state.skyCloudTransmission;
    view.diffuseDeckCoverage=state.diffuseDeckCoverage;
    view.regionalCloudDeck=state.regionalCloudDeck;
    view.precipitationWindTravelXZ=std::array{state.windTravelM[0],state.windTravelM[2]};
    view.skyParametersValid=true;
    view.clouds=state.clouds;
    view.lightning=state.lightning;
}

const NativeTexturePage& nativeStarAtlas() {
    static const auto atlas=[] {
        struct CatalogStar {uint16_t rightAscension;int16_t declination,magnitude,color;};
        // HYG v4.0, CC BY-SA 4.0, see env_modules/data/README.md.
        static constexpr CatalogStar stars[]{
#include "../../env_modules/data/BrightStars.inc"
        };
        constexpr int width=2048,height=1024;
        // A texel identifies its nearest catalogue point and signed tangent
        // offset. Its angular size sets search coverage, not the star's size.
        NativeTexturePage texture{width,height,std::vector<uint8_t>(width*height*4),NativeTextureEncoding::Linear,1};
        constexpr float reach=4.f;
        std::vector<float> nearest(width*height,reach*reach);
        for(const auto& star:stars) {
            const float x=star.rightAscension*(width/36000.f)-.5f;
            const float y=(9000-star.declination)*(height/18000.f)-.5f;
            const float cosDec=std::max(.004f,std::cos(star.declination*std::numbers::pi_v<float>/18000.f));
            const float radius=reach/cosDec;
            const auto magnitude=uint8_t(std::clamp(std::lround((8.f-.01f*star.magnitude)*25.5f),1l,255l));
            const auto color=uint8_t(std::clamp(std::lround((.01f*star.color+.32f)*(255.f/2.52f)),0l,255l));
            const auto offset=[](float d) {return uint8_t(std::clamp(std::lround(128.f+d*(127.f/reach)),0l,255l));};
            for(int iy=std::max(0,int(std::floor(y-reach)));iy<=std::min(height-1,int(std::ceil(y+reach)));++iy) {
                for(int ix=int(std::floor(x-radius));ix<=int(std::ceil(x+radius));++ix) {
                    const float dx=(x-ix)*cosDec,dy=y-iy;
                    const float distance=dx*dx+dy*dy;
                    const size_t tile=size_t(iy)*width+(ix+width)%width;
                    if(distance>=nearest[tile])continue;
                    nearest[tile]=distance;
                    auto* record=texture.rgba.data()+4*tile;
                    record[0]=offset(dx);record[1]=offset(dy);
                    record[2]=magnitude;record[3]=color;
                }
            }
        }
        return texture;
    }();
    return atlas;
}

const NativeTexturePage& nativeMoonAtlas() {
    static const auto atlas=[] {
        // NASA SVS / LRO / LROC albedo and LOLA relief.
        static constexpr uint8_t albedo[]{
#include "../../env_modules/data/MoonAlbedo.inc"
        };
        static constexpr uint8_t relief[]{
#include "../../env_modules/data/MoonRelief.inc"
        };
        constexpr uint32_t width=512,height=256;
        static_assert(sizeof(albedo)==width*height&&sizeof(relief)==width*height);
        NativeTexturePage texture{width,height,std::vector<uint8_t>(width*height*4),NativeTextureEncoding::Linear};
        for(size_t pixel=0;pixel<sizeof(albedo);++pixel) {
            // Store reflectance in linear space so distance mipmaps do not
            // attenuate the dark maria around bright highlands.
            const float encoded=albedo[pixel]/255.f;
            const float linear=encoded<=.04045f?encoded/12.92f:std::pow((encoded+.055f)/1.055f,2.4f);
            texture.rgba[pixel*4]=uint8_t(std::lround(255.f*linear));
            texture.rgba[pixel*4+1]=relief[pixel];
            texture.rgba[pixel*4+3]=255;
        }
        return texture;
    }();
    return atlas;
}

}
