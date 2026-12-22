#pragma once
#include <algorithm>
#include <cmath>

namespace vsgraysim::stations::x8 {
// Gryte et al., ICUAS 2018, Tables IV/V. Static WT fits and numerical
// XFLR5 rate derivatives are different evidence classes. See station_controls.md.
inline constexpr double span=2.1,chord=.357;
struct Coefficients {
    double lift,drag,side,roll,pitch,yaw;
};
inline Coefficients fit(double a,double beta,double de,double da,double p,double q,double r){
    // radians, normalized angular rates, conventional forward/right/down frame
    return {.0867+4.02*a+.278*de+3.87*q,
            .0197+.0791*a+1.06*a*a+.0633*de*de+.148*beta*beta-.00584*beta,
            .00316-.224*beta+.0433*da-.137*p+.0839*r,
            .00413-.0849*beta+.120*da-.404*p+.0555*r,
            .0302-.126*a-.206*de-1.3*q,
            -.000471+.0283*beta-.00339*da+.00437*p-.012*r};
}
inline constexpr double rad=3.14159265358979323846/180.;
inline Coefficients bounded(double alpha,double beta,double de,double da,double p,double q,double r){
    // Continuous extension beyond the longitudinal fit, including loss of
    // effectiveness in stalled/reverse flow. Outside the fit this is estimated.
    const double t=std::clamp((std::abs(alpha)/rad-12.)/13.,0.,1.);
    const double mix=t*t*(3.-2.*t);
    auto c=fit(std::clamp(alpha,-16.*rad,16.*rad),std::clamp(beta,-.45,.45),de,da,p,q,r);
    c.lift+=(.48*std::sin(2.*alpha)-c.lift)*mix;
    c.drag+=(.06+1.25*std::pow(std::sin(alpha),2)+.3*beta*beta-c.drag)*mix;
    c.pitch+=(-.11*std::sin(alpha)-2.*q-c.pitch)*mix;
    c.side+=(-.42*std::sin(beta)-c.side)*mix;
    c.roll+=(-.4*p-c.roll)*mix;
    c.yaw+=(-.06*r-c.yaw)*mix;
    return c;
}
}
