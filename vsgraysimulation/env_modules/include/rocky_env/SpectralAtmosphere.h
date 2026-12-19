#pragma once
#include <algorithm>
#include <cmath>

namespace rockyenv::sensor {
// Band-grey LTE atmosphere. The optical column is calibrated to the existing
// spectral clear-sky zenith query; this is not a line-by-line gas solver.
struct SpectralAtmosphere {
    double airK=293.15, lapseKPerM=.0065, extinctionPerM=0, scaleHeightM=2000;
    static constexpr double earthRadiusM=6371000, topM=18000;
    double height(double altitude,double sineElevation,double distance) const {
        const double r=earthRadiusM+std::max(0.,altitude);
        return std::max(0.,std::sqrt(r*r+distance*distance+2*r*distance*sineElevation)-earthRadiusM);
    }
    double distanceToTop(double altitude,double sineElevation) const {
        const double r=earthRadiusM+std::max(0.,altitude), top=earthRadiusM+topM;
        return std::max(0.,-r*sineElevation+std::sqrt(std::max(0.,r*r*sineElevation*sineElevation+top*top-r*r)));
    }
    template<class Planck> double radiance(double altitude,double sineElevation,Planck B) const {
        const double end=distanceToTop(altitude,std::max(0.,sineElevation));
        double L=0,transmission=1;
        for(int i=0;i<96;++i) {
            const double a=end*std::pow(double(i)/96,2),b=end*std::pow(double(i+1)/96,2);
            const double h=height(altitude,std::max(0.,sineElevation),(a+b)*.5);
            const double absorbed=-std::expm1(-extinctionPerM*std::exp(-h/scaleHeightM)*(b-a));
            L+=transmission*absorbed*B(std::clamp(airK-lapseKPerM*h,210.,330.));
            transmission*=1-absorbed;
        }
        return L;
    }
    template<class Planck> void calibrateZenith(double reference,Planck B) {
        double lo=0,hi=.05;
        // Calibration is at the reference sea-level temperature, not at the
        // weather temperature: changing weather must change emitted radiance.
        auto standard=*this;standard.airK=293.15;
        for(int i=0;i<28;++i) {
            standard.extinctionPerM=(lo+hi)*.5;
            if(standard.radiance(0,1,B)<reference)lo=standard.extinctionPerM;else hi=standard.extinctionPerM;
        }
        extinctionPerM=(lo+hi)*.5;
    }
};
}
