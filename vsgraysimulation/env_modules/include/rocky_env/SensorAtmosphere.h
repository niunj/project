#pragma once
#include <rocky_env/SensorApi.h>
#include <glm/glm.hpp>
#include <functional>

namespace rockyenv::sensor {
struct WeatherObservation {
    glm::dmat4 model{1.};
    int year=2026,month=9,day=26;
    double hours_utc=4.,time_sec=0.;
    float visibility=10000.f,cloud_cover=.5f,wind_speed=6.f,precipitation=0.f,cloud_base_m=1200.f;
};

// A single observation is independent of GPU, graphics context and wall clock.
class SensorAtmosphere {
public:
    void update(const WeatherObservation&);
    EnvAnswer answerAtmosphere(const EnvRequest& r) const {return evaluate(r,{});}
    double cloudContribution(const BandSpec&) const;
    double rainExtinction(const BandSpec&) const;
protected:
    using BandQuery=std::function<bool(double,double,double,double&,double&,double&)>;
    EnvAnswer evaluate(const EnvRequest&,const BandQuery&) const;
    glm::vec3 sunDirEnu_{.3f,.8f,.2f};
    double cloudCover_ = 0.0;         ///< 总云量缓存 (栈内 ICloudQuery 或外部覆盖)
    double cloudBaseM_ = 1200.0;      ///< 云底高度缓存 (m)
    double precip_ = 0.0;             ///< 降水强度缓存 (0..1; R = p·50 mm/h)
    double sunLight_ = 1.0;           ///< 太阳灯光强度因子 (AtmosphereState LDR)
    double isDay_ = 1.0;              ///< 昼因子 (AtmosphereState)
    double sunElevationDeg_ = 65.75;  ///< Cached ephemeris elevation, independent of a viewer.
    bool physical_state_valid_ = false;
    double visibilityM_ = 10000.0;    ///< 能见度 (m)
    double hoursUtc_ = 4.0;
    double simTime_ = 0.0;
};
}
