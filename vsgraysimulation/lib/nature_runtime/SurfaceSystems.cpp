#include <vsgraysim/nature/SurfaceSystems.h>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace vsgraysim::nature {
namespace {
void range(float value,float ceiling,const char* field) {
    if(!(value>=0 && value<=ceiling))throw std::invalid_argument(field);
}
}
void validate(const Profile& p) {
    water::validate(p.water);
    range(p.terrain.heightBlend,1,"invalid terrain blend");
    range(p.terrain.relief,2,"invalid terrain relief");
    range(p.terrain.wetMarginM,5,"invalid water margin");
    range(p.vegetation.transmission,1,"invalid leaf transmission");
    range(p.vegetation.flexibility,1.5f,"invalid leaf flexibility");
    range(p.vegetation.shelter,1,"invalid canopy shelter");
}
Frame evaluate(const Profile& p,const Conditions& c) {
    validate(p);
    if(!std::isfinite(c.headingDegrees)||!std::isfinite(c.windAzimuthDegrees)||
       !std::isfinite(c.seconds)||!std::isfinite(c.windMps)||!std::isfinite(c.wetness)||
       !std::isfinite(c.snow)||!std::isfinite(c.currentXZ[0])||!std::isfinite(c.currentXZ[1]))
        throw std::invalid_argument("nonfinite nature conditions");
    constexpr double tau=2*std::numbers::pi;
    const auto phase=[&](double hz){
        return float(std::remainder(c.seconds,tau/hz)*hz);
    };
    const double angle=(std::remainder(c.windAzimuthDegrees,360.)-std::remainder(c.headingDegrees,360.))*tau/360.;
    const float speed=std::clamp(c.windMps,0.f,75.f);
    const float damp=std::clamp(c.wetness,0.f,1.f);
    const float snow=std::clamp(c.snow,0.f,1.f);
    const float bend=p.vegetation.flexibility*(1.f-.21f*damp)*(1.f-.58f*snow)/(speed+3.2f);
    Frame out{};
    out.windXZ={speed*float(std::sin(angle)),-speed*float(std::cos(angle))};
    out.grassWind={out.windXZ[0]*bend,out.windXZ[1]*bend,phase(1.45),phase(4.67)};
    auto& f=out.surface;
    f.ground={p.terrain.heightBlend,p.terrain.relief,p.terrain.wetMarginM,damp};
    f.plants={p.vegetation.transmission*(1.f-.7f*snow),p.vegetation.shelter,snow,phase(.79)};
    out.waterState=water::evaluate(p.water,c.seconds,c.currentXZ);
    f.water=out.waterState.optics;
    f.flow=out.waterState.flow;
    return out;
}
}
