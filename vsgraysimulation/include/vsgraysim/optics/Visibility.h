#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace vsgraysim::optics {
inline float aerosol(float turbidity,float humidity,float wind,float seasonal=1.f) {
    return std::clamp(turbidity*(1.f+.60f*humidity)*(1.f+std::min(wind/80.f,.35f))*seasonal,.35f,8.f);
}
inline float suspendedBudget(float visibilityM,float aerosolDensity) {
    return std::max(0.f,3.912f/std::max(10.f,visibilityM)-13.558e-6f-4.444e-6f*aerosolDensity);
}
inline std::array<float,4> precipitation(float visibilityExtinction,float rainMmHour,float snowMmHour,
                                         float cloudBaseM,float cloudTopM) {
    // Divide the existing surface visibility budget between suspended haze
    // and falling hydrometeors. Rate-to-extinction curves are approximate;
    // flakes have more extinction per unit water equivalent than drops.
    const float rain=3.7e-5f*std::pow(std::max(0.f,rainMmHour),.73f);
    const float snow=4.4e-4f*std::pow(std::max(0.f,snowMmHour),.79f);
    const float requested=rain+snow;
    if(requested<=0.f||visibilityExtinction<=0.f)return {};
    const float layerShare=(.70f-.18f*(snow/requested));
    const float fraction=std::min(1.f,layerShare*visibilityExtinction/requested);
    const float base=std::clamp(cloudBaseM,100.f,6500.f);
    const float thickness=std::max(120.f,cloudTopM-cloudBaseM);
    const float start=std::max(45.f,.74f*base);
    const float end=base+std::clamp(.18f*thickness,90.f,740.f);
    return {rain*fraction,snow*fraction,start,end};
}
}
