#pragma once

#include <array>
#include <cmath>
#include <utility>

namespace vsgraysim::render::detail {

struct CelestialOrbit {
    std::array<double,3> sunEcef, moonEcef;
    double greenwichSiderealRadians;
};

// Low-precision solar and lunar orbital elements and lunar perturbations
// adapted from Rocky Ephemeris (Copyright 2023 Pelican Mapping, MIT;
// LICENSES/rocky-mit.txt). Distances are geocentric radii in metres.
// Use this same approximation for native render views and the existing sky
// bridge. Apply observer parallax after the common Earth-fixed transform.
inline CelestialOrbit celestialOrbit(long long daysUtcSince1970,double hoursUtc) {
    constexpr double rad=3.14159265358979323846/180.;
    constexpr long long days1999December31=10956,days2000January1=10957;
    const double t=daysUtcSince1970-days1999December31+hoursUtc/24.;
    const double ms=(356.0470+.9856002585*t)*rad,ws=(282.9404+4.70935e-5*t)*rad;
    const double ls=ms+ws,tilt=(23.4393-3.563e-7*t)*rad;
    // USNO approximate GMST with UTC as proxy for UT1, shared by the stellar
    // background, the Sun and the Moon.
    const double midnight=daysUtcSince1970-days2000January1-.5;
    const double centuries=(midnight+hoursUtc/24.)/36525.;
    const double sidereal=15.*rad*std::remainder(6.697375+.065709824279*midnight+1.0027379*hoursUtc+
                                               .0000258*centuries*centuries,24.);
    const double rotationCos=std::cos(sidereal),rotationSin=std::sin(sidereal);
    const auto toEarthFixed=[&](double longitude,double latitude,double radius) {
        const double x=radius*std::cos(longitude)*std::cos(latitude);
        const double y=radius*std::sin(longitude)*std::cos(latitude),z=radius*std::sin(latitude);
        const double equatorialY=y*std::cos(tilt)-z*std::sin(tilt);
        return std::array{x*rotationCos+equatorialY*rotationSin,
            -x*rotationSin+equatorialY*rotationCos,y*std::sin(tilt)+z*std::cos(tilt)};
    };
    const auto orbit=[](double anomaly,double eccentricity,double axis) {
        double e=anomaly;
        for(int i=0;i<5;++i)e-=(e-eccentricity*std::sin(e)-anomaly)/(1.-eccentricity*std::cos(e));
        const double x=axis*(std::cos(e)-eccentricity);
        const double y=axis*std::sqrt(1.-eccentricity*eccentricity)*std::sin(e);
        return std::pair{std::atan2(y,x),std::hypot(x,y)};
    };
    const auto sun=orbit(ms,.016709-1.151e-9*t,149597870700.);
    const double node=(125.1228-.0529538083*t)*rad,wm=(318.0634+.1643573223*t)*rad;
    const double mm=(115.3654+13.0649929509*t)*rad,inc=5.1454*rad;
    const auto moon=orbit(mm,.0549,60.2666);
    const double u=moon.first+wm;
    using std::cos;
    using std::sin;
    const double x=cos(node)*cos(u)-sin(node)*sin(u)*cos(inc);
    const double y=sin(node)*cos(u)+cos(node)*sin(u)*cos(inc);
    const double lm=node+wm+mm,D=lm-ls,F=lm-node;
    const double longitude=std::atan2(y,x)+rad*(-1.274*sin(mm-2*D)+.658*sin(2*D)-.186*sin(ms)
        -.059*sin(2*mm-2*D)-.057*sin(mm-2*D+ms)+.053*sin(mm+2*D)+.046*sin(2*D-ms)
        +.041*sin(mm-ms)-.035*sin(D)-.031*sin(mm+ms)-.015*sin(2*F-2*D)+.011*sin(mm-4*D));
    const double latitude=std::atan2(sin(u)*sin(inc),std::hypot(x,y))+rad*(-.173*sin(F-2*D)
        -.055*sin(mm-F-2*D)-.046*sin(mm+F-2*D)+.033*sin(F+2*D)+.017*sin(2*mm+F));
    // Truncated lunar distance series (Meeus, Astronomical Algorithms,
    // Table 47.A). Include the principal solar perturbations to resolve
    // changes in the apparent disc around successive perigees.
    const double moonKm=385000.56-20905.355*cos(mm)-3699.111*cos(2*D-mm)-2955.968*cos(2*D)
        -569.925*cos(2*mm)+246.158*cos(2*D-2*mm)-152.138*cos(2*D-ms-mm)
        -170.733*cos(2*D+mm)-204.586*cos(2*D-ms)-129.620*cos(ms-mm)
        +108.743*cos(D)+104.755*cos(ms+mm)+48.888*cos(ms)+79.661*cos(mm-2*F)
        -34.782*cos(4*D-mm)-23.210*cos(3*mm)-21.636*cos(4*D-2*mm)
        +24.208*cos(2*D+ms-mm)+30.824*cos(2*D+ms);
    const double moonRadius=1000.*moonKm;
    return {toEarthFixed(sun.first+ws,0.,sun.second),toEarthFixed(longitude,latitude,moonRadius),sidereal};
}

}
