#include <vsgraysim/water_runtime/WaterRuntime.h>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace vsgraysim::water {
namespace {
bool finite(XZ v) { return std::isfinite(v[0])&&std::isfinite(v[1]); }
constexpr double tau=2.*std::numbers::pi;
}
void validate(const nature::Water& p) {
    if(p.body>nature::WaterBody::River || !(p.suspendedMatterPerM>=0&&p.suspendedMatterPerM<=8)
       || !(p.breaking>=0&&p.breaking<=2) || !(p.caustics>=0&&p.caustics<=1)
       || !(p.fetchM>=0&&p.fetchM<=2.e7f)
       || (p.currentMps&&(!finite(*p.currentMps)||std::hypot((*p.currentMps)[0],(*p.currentMps)[1])>100)))
        throw std::invalid_argument("invalid water profile");
}
State evaluate(const nature::Water& p,double seconds,XZ current) {
    validate(p);
    if(!std::isfinite(seconds)||!finite(current))throw std::invalid_argument("invalid water conditions");
    current=p.currentMps.value_or(current);
    const float speed=std::min(12.f,std::hypot(current[0],current[1]));
    const auto phase=[&](double rate){return float(std::remainder(seconds,tau/rate)*rate);};
    const bool sea=p.body==nature::WaterBody::Ocean,river=p.body==nature::WaterBody::River;
    const float fetch=p.fetchM>0?p.fetchM:sea?0.f:river?25.f:500.f;
    // Finite fetch is a visual spectral filter, not a depth measurement.
    const float cutoff=fetch>0?float(tau)/std::max(.4f,.58f*std::sqrt(fetch)):0.f;
    return {{p.suspendedMatterPerM,p.breaking*(sea?1.f:river?.36f:.16f),p.caustics,
             sea?1.f:river?.68f:.52f},
            {current[0],current[1],phase(1.18+3.9*speed),phase(1.93+8.7*speed)},
            cutoff,sea?1.f:river?.44f:.55f};
}
float State::amplitudeScale(float k) const noexcept {
    if(cutoffK==0.f)return waveGain;
    const float ratio=cutoffK/std::max(k,1.e-6f);
    return waveGain/(1.f+ratio*ratio);
}
Impact impact(const nature::Water& p,XZ center,double birth,float radius,float speed,uint32_t seed) {
    validate(p);
    if(!finite(center)||!std::isfinite(birth)||!(radius>0&&radius<=100)||!(speed>0&&speed<=1000))
        throw std::invalid_argument("invalid water impact");
    const float width=std::clamp(radius,.22f,8.f);
    const float k=float(tau)/(width*3.5f);
    const float energy=std::min(1.f,speed/std::sqrt(9.80665f*width));
    const float life=std::clamp(4.f+width*2.5f,4.f,14.f);
    // Gravity-wave group speed. The injected energy saturates for strong impacts.
    return {{center,birth,.32f*width*energy,width,.5f*std::sqrt(9.80665f/k),life,k},
            {center,{0,-1},birth,width*1.8f,width*1.6f,energy*.95f,
             life*(p.body==nature::WaterBody::Ocean?1.f:.6f),seed}};
}
std::optional<Ring> sample(const Wake& w,double seconds,XZ current) {
    const double age=seconds-w.birthSeconds;
    if(!(age>0&&age<w.lifetimeSeconds))return {};
    const auto amplitude=float(w.amplitudeM*(-std::expm1(-6.*age))*
            std::exp(-.38*age)*std::pow(1.-age/w.lifetimeSeconds,3.));
    if(amplitude<=1.e-5f)return {};
    return Ring{{float(w.position[0]+current[0]*age),float(w.position[1]+current[1]*age)},
                 .55f*w.widthM+float(w.radialSpeedMps*age),amplitude};
}
}
