#pragma once

#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/radio/Propagation.h>
#include <rocky_env/GpuSensorRuntime.h>
#include <cmath>
#include <complex>
#include <numbers>

namespace vsgraysim::earth {
// First-order equivalent reflectivity for stratiform precipitation. Snow
// intensity is liquid equivalent. These climatological Z-R and Z-S fits
// are not a calibration of a particular storm, receiver or polarisation.
inline rockyenv::sensor::PulseWeather pulseWeather(
    const VoxelSceneSnapshot& scene,const rockyenv::sensor::RadarChainParams& radar,
    const rockyenv::sensor::GpuAperture& view,double time,glm::dvec3 velocity={}) {
    using namespace rockyenv::sensor;
    if(!scene.weather.enabled)return {};
    const auto w=scene.weather.sample(time);
    if(w.rain<=0&&w.snow<=0)return {};
    constexpr double c=299792458.,pi=std::numbers::pi;
    const auto dir=glm::normalize(view.forward);
    const double height=scene.anchor.alt_m+view.position.y;
    const double ceiling=w.cloudBase+.18*(w.cloudTop-w.cloudBase);
    double first=0,last=radar.range_max_m;
    if(dir.y>1e-8)last=std::min(last,(ceiling-height)/dir.y);
    else if(dir.y< -1e-8)first=std::max(0.,(ceiling-height)/dir.y);
    else if(height>ceiling)return {};
    if(last<=first)return {};
    const double ghz=c*1.e-9/radar.lambda;
    double loss=0;
    if(w.rain>0&&ghz>=1&&ghz<=1000){
        const auto answer=radio::evaluate("p838_rain",{{"frequency_ghz",ghz},
            {"rain_rate_mm_h",std::min(500.,w.rain)},{"elevation_deg",std::asin(std::clamp(dir.y,-1.,1.))*180/pi},
            {"tilt_deg",45.}});
        loss=answer.value.value_or(0.);
    }
    // Equivalent water reflectivity in mm^6/m^3 -> volume cross section
    // m^-1. The Rayleigh closure is limited to centimetric radar.
    const double rainZ=200.*std::pow(w.rain,1.6),snowZ=75.*w.snow*w.snow;
    const double eta=std::pow(pi,5)*.93e-18/std::pow(std::max(.01,radar.lambda),4);
    const double rain=eta*rainZ,snow=eta*snowZ;
    // Independent scattering loss for dry snow; no rain law applied to ice.
    loss+=4342.94482*(2./3.)*snow;
    const double dr=c/(2.*(radar.sample_rate_hz>0?radar.sample_rate_hz:radar.bandwidth_hz));
    const double solidAngle=pi*std::pow(radar.beam_width_rad,2)/(2.*std::log(2.));
    const bool coherent=radar.propagation==RadarPropagationModel::CoherentSurface;
    const double gain=coherent?radar.receiver_voltage_gain*radar.lambda/std::pow(4*pi,1.5):1.;
    const double rms=gain*std::sqrt(radar.transmit_power_w*solidAngle*dr*(rain+snow));
    const double az=(w.windAzimuth-scene.anchor.heading_deg)*pi/180.;
    const double fall=(rain*6.+snow*1.2)/std::max(1.e-30,rain+snow);
    const glm::dvec3 drift{w.windSpeed*std::sin(az),-fall,-w.windSpeed*std::cos(az)};
    const double radial=glm::dot(drift-velocity,dir);
    const double phase=std::remainder(-4*pi*radial*time/radar.lambda,2*pi);
    return {float(first),float(last),float(loss),float(rms),float(phase)};
}

inline float weatherTransmission(const rockyenv::sensor::PulseWeather& p,double range){
    // One-way power dB/km -> round-trip voltage gain.
    return float(std::exp(-.0002302585092994*p.dbKm*std::max(0.,std::min(range,double(p.endM))-p.startM)));
}
} // namespace vsgraysim::earth
