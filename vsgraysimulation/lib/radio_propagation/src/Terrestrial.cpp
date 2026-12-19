#include "PathModels.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace vsgraysim::radio::detail {
namespace {
constexpr double earthRadiusKm=6371.;
constexpr double pi=3.14159265358979323846;
constexpr double lowest=-std::numeric_limits<double>::infinity();
using Profile=std::vector<TerrainProfileSample>;

struct ClimatePath {
    double seaFraction,longestLandKm,longestInlandKm;
};

ClimatePath climatePath(const Profile& profile)
{
    double sea=0.,land=0.,inland=0.,longestLand=0.,longestInland=0.;
    for (size_t i=0;i<profile.size();++i) {
        const auto& point=profile[i];
        const auto left=i?(profile[i-1].distanceKm+point.distanceKm)*.5:0.;
        const auto right=i+1<profile.size()?(point.distanceKm+profile[i+1].distanceKm)*.5:point.distanceKm;
        const auto length=right-left;
        if (point.zone==RadioClimateZone::sea) sea+=length;
        land=point.zone==RadioClimateZone::sea?0.:land+length;
        inland=point.zone==RadioClimateZone::inland?inland+length:0.;
        longestLand=std::max(longestLand,land);
        longestInland=std::max(longestInland,inland);
    }
    return {sea/profile.back().distanceKm,longestLand,longestInland};
}

double inverseNormal(double p)
{
    // Attachment 2. The exact median avoids residual error in the approximation.
    if (p==.5) return 0.;
    const auto t=std::sqrt(-2.*std::log(std::clamp(std::min(p,1.-p),1e-6,.5)));
    const auto x=t-((.010328*t+.802853)*t+2.515516698)/(((.001308*t+.189269)*t+1.432788)*t+1.);
    return p<.5?x:-x;
}

double clearanceParameter(double x,double distance,double elevation,double tx,double rx,double radius,double wavelength)
{
    const auto rest=distance-x;
    return (elevation+500.*x*rest/radius-(tx*rest+rx*x)/distance)*
        std::sqrt(.002*distance/(wavelength*x*rest));
}

struct Horizons {
    double txMrad,rxMrad,angularMrad,txKm,rxKm;
    size_t txIndex,rxIndex;
    bool transhorizon;
};

Horizons horizons(const Profile& profile,double tx,double rx,double radius,double wavelength)
{
    const auto dist=profile.back().distanceKm;
    const auto elevation=[radius](double height,double range) {
        return 1000.*std::atan(height/(1000.*range)-range/(2.*radius));
    };
    double txMax=lowest,rxMax=lowest,nuMax=lowest;
    size_t txIndex=1,rxIndex=1,clearIndex=1;
    for (size_t i=1;i+1<profile.size();++i) {
        const auto& point=profile[i];
        const auto thTx=elevation(point.elevationMslM-tx,point.distanceKm);
        const auto thRx=elevation(point.elevationMslM-rx,dist-point.distanceKm);
        const auto nu=clearanceParameter(point.distanceKm,dist,point.elevationMslM,tx,rx,radius,wavelength);
        if (thTx>txMax) {txMax=thTx;txIndex=i;}
        if (thRx>=rxMax) {rxMax=thRx;rxIndex=i;}
        if (nu>=nuMax) {nuMax=nu;clearIndex=i;}
    }
    const auto direct=elevation(rx-tx,dist);
    const bool transhorizon=txMax>direct;
    if (!transhorizon) {
        txIndex=rxIndex=clearIndex;
        txMax=direct;
        rxMax=elevation(tx-rx,dist);
    }
    return {txMax,rxMax,1000.*dist/radius+txMax+rxMax,
        profile[txIndex].distanceKm,dist-profile[rxIndex].distanceKm,txIndex,rxIndex,transhorizon};
}

struct SmoothHeights {
    double txDiffraction,rxDiffraction,txDuct,rxDuct,roughness;
};

SmoothHeights smoothHeights(const Profile& profile,double tx,double rx,const Horizons& h)
{
    const auto dist=profile.back().distanceKm;
    double v1=0.,v2=0.,obstruction=lowest,txSlope=lowest,rxSlope=lowest;
    for (size_t i=1;i<profile.size();++i) {
        const auto& a=profile[i-1];
        const auto& b=profile[i];
        const auto step=b.distanceKm-a.distanceKm;
        v1+=step*(b.elevationMslM+a.elevationMslM);
        v2+=step*(b.elevationMslM*(2.*b.distanceKm+a.distanceKm)+a.elevationMslM*(b.distanceKm+2.*a.distanceKm));
        if (i+1==profile.size()) break;
        const auto excess=b.elevationMslM-(tx*(dist-b.distanceKm)+rx*b.distanceKm)/dist;
        obstruction=std::max(obstruction,excess);
        txSlope=std::max(txSlope,excess/b.distanceKm);
        rxSlope=std::max(rxSlope,excess/(dist-b.distanceKm));
    }
    const auto txSmooth=(2.*v1*dist-v2)/(dist*dist);
    const auto rxSmooth=(v2-v1*dist)/(dist*dist);
    const auto txDuct=std::min(txSmooth,profile.front().elevationMslM);
    const auto rxDuct=std::min(rxSmooth,profile.back().elevationMslM);
    const auto slope=(rxDuct-txDuct)/dist;
    double roughness=0.;
    for (size_t i=h.txIndex;i<=h.rxIndex;++i)
        roughness=std::max(roughness,profile[i].elevationMslM-txDuct-slope*profile[i].distanceKm);
    const auto adjustment=obstruction>0.?obstruction/(txSlope+rxSlope):0.;
    return {tx-std::min(txSmooth-adjustment*txSlope,profile.front().elevationMslM),
        rx-std::min(rxSmooth-adjustment*rxSlope,profile.back().elevationMslM),tx-txDuct,rx-rxDuct,roughness};
}

double bullington(const Profile& profile,double tx,double rx,double radius,double lambda,bool smooth)
{
    const auto dist=profile.back().distanceKm;
    double txSlope=lowest,rxSlope=lowest,nu=lowest;
    for (size_t i=1;i+1<profile.size();++i) {
        const auto& point=profile[i];
        const auto x=point.distanceKm;
        const auto surface=smooth?0.:point.elevationMslM+point.clutterHeightM;
        const auto height=surface+500.*x*(dist-x)/radius;
        txSlope=std::max(txSlope,(height-tx)/x);
        rxSlope=std::max(rxSlope,(height-rx)/(dist-x));
        nu=std::max(nu,clearanceParameter(x,dist,surface,tx,rx,radius,lambda));
    }
    const auto directSlope=(rx-tx)/dist;
    if (txSlope>directSlope) {
        const auto x=(rx-tx+rxSlope*dist)/(txSlope+rxSlope);
        nu=(txSlope-directSlope)*x*std::sqrt(.002*dist/(lambda*x*(dist-x)));
    }
    const auto u=nu-.1;
    const auto loss=nu>-.78?6.9+20.*std::log10(std::hypot(u,1.)+u):0.;
    return loss-std::expm1(-loss/6.)*(10.+.02*dist);
}

double sphericalFirstTerm(double frequency,double distance,double tx,double rx,double radius,double sea,bool vertical)
{
    const auto ground=[=](double permittivity,double conductivity) {
        const auto s=18.*conductivity/frequency;
        auto k=.036*std::pow(radius*frequency,-1./3.)*std::pow(std::hypot(permittivity-1.,s),-.5);
        if (vertical) k*=std::hypot(permittivity,s);
        const auto k2=k*k,k4=k2*k2;
        const auto beta=(1.+1.6*k2+.67*k4)/(1.+4.5*k2+1.53*k4);
        const auto x=21.88*beta*std::cbrt(frequency/(radius*radius))*distance;
        const auto fy=.9575*beta*std::cbrt(frequency*frequency/radius);
        const auto fx=x>=1.6?11.+10.*std::log10(x)-17.6*x:-20.*std::log10(x)-5.6488*std::pow(x,1.425);
        const auto heightGain=[=](double h) {
            const auto b=beta*fy*h;
            const auto gain=b>2.?17.6*std::sqrt(b-1.1)-5.*std::log10(b-1.1)-8.:
                20.*std::log10(b+.1*b*b*b);
            return std::max(gain,2.+20.*std::log10(k));
        };
        return -fx-heightGain(tx)-heightGain(rx);
    };
    return sea*ground(80.,5.)+(1.-sea)*ground(22.,.003);
}

double sphericalDiffraction(double frequency,double distance,double tx,double rx,double radius,double sea,bool vertical)
{
    const auto heightSum=std::sqrt(tx)+std::sqrt(rx);
    if (distance>=std::sqrt(.002*radius)*heightSum)
        return sphericalFirstTerm(frequency,distance,tx,rx,radius,sea,vertical);
    const auto curvature=250.*distance*distance/(radius*(tx+rx));
    const auto c=(tx-rx)/(tx+rx);
    const auto ratio=1.5*c*std::sqrt(3.*curvature/std::pow(curvature+1.,3.));
    const auto b=2.*std::sqrt((curvature+1.)/(3.*curvature))*std::cos((pi+std::acos(std::clamp(ratio,-1.,1.)))/3.);
    const auto d1=.5*distance*(1.+b),d2=distance-d1;
    const auto clearance=((tx-500.*d1*d1/radius)*d2+(rx-500.*d2*d2/radius)*d1)/distance;
    const auto required=17.456*std::sqrt(d1*d2*(.2998/frequency)/distance);
    if (clearance>=required) return 0.;
    const auto fittedRadius=500.*std::pow(distance/heightSum,2.);
    return (1.-clearance/required)*std::max(0.,sphericalFirstTerm(frequency,distance,tx,rx,fittedRadius,sea,vertical));
}

double logSumDb(double a,double b,double scale)
{
    const auto larger=std::max(a,b);
    return larger+scale*std::log1p(std::exp(-std::abs(a-b)/scale));
}
}

Evaluation terrestrial(const Values& in,const Profile& profile)
{
    if (profile.size()<3||profile.size()>8193||profile.front().distanceKm!=0.) return {"invalid_terrain_profile",{},{}};
    double previous=-1.;
    for (const auto& point:profile) {
        const auto zone=point.zone;
        if (!(point.distanceKm>previous && point.distanceKm<=3000. && point.elevationMslM>=-500. &&
              point.elevationMslM<=9000. && point.clutterHeightM>=0. && point.clutterHeightM<=2000.) ||
            (zone!=RadioClimateZone::sea && zone!=RadioClimateZone::coastalLand && zone!=RadioClimateZone::inland))
            return {"invalid_terrain_profile",{},{}};
        previous=point.distanceKm;
    }
    const auto polarization=in.at("polarization");
    const auto distance=profile.back().distanceKm;
    if (distance<.25 || (polarization!=0. && polarization!=1.)) return {"input_out_of_range",{},{}};
    const auto f=in.at("frequency_hz")/1e9,lambda=.2998/f,p=in.at("time_percent");
    const auto tx=profile.front().elevationMslM+in.at("tx_agl_m"),rx=profile.back().elevationMslM+in.at("rx_agl_m");
    const auto radius=earthRadiusKm*157./(157.-in.at("delta_n_per_km"));
    const auto zones=climatePath(profile);
    const auto phi=std::abs(in.at("midpoint_lat_deg"));
    const auto tau=-std::expm1(-.000412*std::pow(zones.longestInlandKm,2.41));
    const auto mu1=std::min(1.,std::pow(std::pow(10.,-zones.longestLandKm/(16.-6.6*tau))+
        std::pow(10.,-5.*(.496+.354*tau)),.2));
    const auto beta0=phi<=70.?std::pow(10.,-.015*phi+1.67)*std::pow(mu1,1.-.935+.0176*phi):4.17*std::pow(mu1,1.3);
    const auto h=horizons(profile,tx,rx,radius,lambda);
    const auto smooth=smoothHeights(profile,tx,rx,h);
    const auto fs=92.4+20.*std::log10(f*std::hypot(distance,(tx-rx)/1000.));
    const auto shortTerm=2.6*-std::expm1(-(h.txKm+h.rxKm)/10.);
    const auto los=fs+shortTerm*std::log10(p/50.);
    const auto losBeta=fs+shortTerm*std::log10(beta0/50.);
    const auto diffraction=[&](double r) {
        const auto actual=bullington(profile,tx,rx,r,lambda,false);
        const auto smoothBull=bullington(profile,smooth.txDiffraction,smooth.rxDiffraction,r,lambda,true);
        const auto spherical=sphericalDiffraction(f,distance,smooth.txDiffraction,smooth.rxDiffraction,r,zones.seaFraction,polarization==1.);
        return actual+std::max(0.,spherical-smoothBull);
    };
    const auto diffraction50=diffraction(radius);
    const auto fi=p>=50.?0.:p<=beta0?1.:inverseNormal(p/100.)/inverseNormal(beta0/100.);
    const auto dif=fi==0.?diffraction50:diffraction50+fi*(diffraction(3.*earthRadiusKm)-diffraction50);
    const auto scatter=190.1+25.*std::log10(f)-2.5*std::pow(std::log10(f/2.),2.)+20.*std::log10(distance)+
        .573*h.angularMrad-.15*in.at("sea_level_refractivity")-10.125*std::pow(std::log10(50./p),.7);
    const auto f13=std::cbrt(f);
    const auto shielding=[=](double angle,double km) {
        const auto t=std::max(0.,angle-.1*km);
        return 20.*std::log10(1.+.361*t*std::sqrt(f*km))+.264*t*f13;
    };
    const auto ductCoupling=[=](double coast,double km,double elevation) {
        return zones.seaFraction>=.75 && coast<=5. && coast<=km?
            -3.*std::exp(-.25*coast*coast)*(1.+std::tanh(.07*(50.-elevation))):0.;
    };
    const auto dct=profile.front().zone==RadioClimateZone::sea?0.:in.at("tx_coast_km");
    const auto dcr=profile.back().zone==RadioClimateZone::sea?0.:in.at("rx_coast_km");
    const auto fixed=102.45+20.*std::log10(f*(h.txKm+h.rxKm))+(f<.5?45.375-137.*f+92.5*f*f:0.)+
        shielding(h.txMrad,h.txKm)+shielding(h.rxMrad,h.rxKm)+ductCoupling(dct,h.txKm,tx)+ductCoupling(dcr,h.rxKm,rx);
    const auto angle=1000.*distance/radius+std::min(h.txMrad,.1*h.txKm)+std::min(h.rxMrad,.1*h.rxKm);
    const auto alpha=std::max(-.6-3.5e-9*std::pow(distance,3.1)*tau,-3.4);
    const auto effectiveHeight=std::sqrt(smooth.txDuct)+std::sqrt(smooth.rxDuct);
    const auto mu2=std::min(1.,std::pow(500./radius*std::pow(distance/effectiveHeight,2.),alpha));
    const auto mu3=std::exp(-4.6e-5*std::max(0.,smooth.roughness-10.)*(43.+6.*std::min(distance-h.txKm-h.rxKm,40.)));
    const auto beta=beta0*mu2*mu3,logBeta=std::log10(beta);
    const auto gamma=1.076/std::pow(2.0058-logBeta,1.012)*std::exp(-(9.51-4.8*logBeta+.198*logBeta*logBeta)*1e-6*std::pow(distance,1.13));
    const auto duct=fixed+5e-5*radius*f13*angle-12.+(1.2+.0037*distance)*std::log10(p/beta)+12.*std::pow(p/beta,gamma);
    const auto landDiff=(1.-zones.seaFraction)*dif;
    const auto lowerLos=p<beta0?los+landDiff:fs+diffraction50+fi*(losBeta+landDiff-fs-diffraction50);
    const auto lowerDuct=logSumDb(duct,los,2.5);
    const auto fk=.5*(1.-std::tanh(1.5*(distance-20.)/20.));
    const auto fj=.5*(1.-std::tanh(2.4*(h.angularMrad-.3)/.3));
    const auto blend=los+dif-(1.-fk)*std::max(0.,los+dif-lowerDuct);
    const auto combined=-logSumDb(-scatter,-(blend+fj*(lowerLos-blend)),5./std::log(10.));
    // P.1812 §4.7–4.9. Caller supplies sigma already adjusted for receiver height,
    // or computes it from local clutter and resolution before invoking this API.
    const auto sigma=profile.back().zone==RadioClimateZone::sea?0.:in.at("outdoor_sigma_db");
    const auto loss=std::max(los,combined-inverseNormal(in.at("location_percent")/100.)*sigma);
    if (!std::isfinite(loss)) return {"outside_terrestrial_geometry",{},{}};
    return {"ok",loss,{{"free_space_db",fs},{"diffraction_db",dif},{"troposcatter_db",scatter},
        {"ducting_db",duct},{"field_strength_dbuv_m_at_1kw_erp",199.36+20.*std::log10(f)-loss},
        {"effective_radius_km",radius},{"sea_fraction",zones.seaFraction},{"beta0_percent",beta0},
        {"tx_horizon_km",h.txKm},{"rx_horizon_km",h.rxKm},{"transhorizon",h.transhorizon?1.:0.}}};
}
}
