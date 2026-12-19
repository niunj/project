#include <rocky_env/PhysicalSky.h>
/// @file AtmospherePhysics.cpp —— 大气物理光照计算 (两后端共用)。
/// P1-1: 支持 EnvWeather 联动 (能见度/云量/风速 → 大气参数)
/// P1-2: 支持能见度/雾联动 (visibility → 消光系数)
#include "AtmospherePhysics.h"
#include "AtmosphereLUT.h"
#include <rocky_env/SensorApi.h>
#include <rocky_env/SensorSky.h>
#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <algorithm>
#include <stdexcept>

#include <vsg/maths/vec3.h>

#include <cmath>

namespace rockyenv {

AtmosphereState computeAtmosphere(const SkyBodies& b,float turbidity,float exposure,const WeatherParams& w) {
    const auto body=[](const SkyBody& source) {
        return physical::SkyBody{simcore::toBody(source.dirECEF),simcore::toBody(source.dirENU),
            source.elDeg,source.azDeg,source.angularRadius};
    };
    const auto s=physical::computeAtmosphere({body(b.sun),body(b.moon),b.moonPhase,b.greenwichSiderealRadians,b.valid},
        turbidity,exposure,{w.visibility,w.cloud_cover,w.wind_speed,w.precipitation});
    AtmosphereState out;
    out.sun_dir_enu=simcore::toScene(s.sun_dir_enu);
    out.sun_el_deg=s.sun_el_deg;
    out.sun_light=simcore::toScene(s.sun_light);
    out.sun_az_deg=s.sun_az_deg;
    out.ambient_light=simcore::toScene(s.ambient_light);
    out.moon_el_deg=s.moon_el_deg;
    out.moon_dir_enu=simcore::toScene(s.moon_dir_enu);
    out.moon_phase=s.moon_phase;
    out.moon_light=simcore::toScene(s.moon_light);
    out.exposure=s.exposure;
    out.zenith_color=simcore::toScene(s.zenith_color);
    out.turbidity=s.turbidity;
    out.horizon_color=simcore::toScene(s.horizon_color);
    out.is_day=s.is_day;
    out.extinction_coeff=s.extinction_coeff;
    out.visibility=s.visibility;
    out._pad5=s._pad5;
    out._pad6=s._pad6;
    return out;
}

bool sampleAtmospherePath(const AtmosphereState& state, const vsg::dvec3& sunECEF,
                          const vsg::dvec3& fromECEF, const vsg::dvec3& toECEF,
                          const AtmosphereLUT* lut, vsg::vec3& tau, vsg::vec3& pathRadiance) {
    physical::SunTransmission sample;
    if(lut)sample=[lut](float height,float cosine) {
        return simcore::toBody(lut->sampleTransmittanceCPU(height,cosine));
    };
    glm::vec3 transmission{},radiance{};
    if(!physical::sampleAtmospherePath(simcore::toBody(state.sun_light),simcore::toBody(sunECEF),
            simcore::toBody(fromECEF),simcore::toBody(toECEF),transmission,radiance,sample))return false;
    tau=simcore::toScene(transmission);
    pathRadiance=simcore::toScene(radiance);
    return true;
}

// Shared spectral query used by both the rendering facade and headless execution.
bool sampleBandSky(const AtmosphereState& state, double lambda_min_m, double lambda_max_m,
                   double view_el_deg, double& L_sky, double& sigma, double& esun) {
    return sensor::sampleSkyBand({state.sun_el_deg,state.is_day,state.visibility},lambda_min_m,lambda_max_m,
                                 view_el_deg,L_sky,sigma,esun);
}

}  // namespace rockyenv
