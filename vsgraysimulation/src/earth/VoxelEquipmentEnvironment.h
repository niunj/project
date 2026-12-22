#pragma once

#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/earth/SceneWeather.h>
#include <rocky_env/SensorAtmosphere.h>
#include <simcore/NativeGeodesy.h>
#include <algorithm>
#include "ScientificAtmosphere.h"

namespace vsgraysim::earth {

// Builds only inputs to the aperture radiance provider. Camera gain, exposure
// and postprocessing cannot change this atmosphere or the scene lighting.
inline rockyenv::sensor::EnvAnswer sampleEquipmentAtmosphere(const VoxelSceneSnapshot& state,
    const glm::dvec3& position, double seconds, double visibility, const rockyenv::sensor::BandSpec& band) {
    rockyenv::sensor::WeatherObservation frame;
    frame.model = simcore::geo::nativegeo::makeEnuToWorldMatrix(state.anchor);
    const auto world=frame.model*glm::dvec4(position,1.);
    frame.time_sec = seconds;
    const auto utc = sceneUtc(state.utcOrigin,seconds);
    frame.year = utc.year;
    frame.month = utc.month;
    frame.day = utc.day;
    frame.hours_utc = utc.hours;
    frame.cloud_cover = 0;
    frame.wind_speed = 0;
    frame.visibility = visibility;
    if (state.weather.enabled) {
        const auto weather = state.weather.sample(seconds);
        frame.cloud_cover = weather.cover;
        frame.wind_speed = weather.windSpeed;
        frame.visibility = weather.visibility;
        frame.precipitation = std::min(1.,weather.rain/50.);
        frame.cloud_base_m = weather.cloudBase;
    }
    rockyenv::sensor::SensorAtmosphere service;
    service.update(frame);
    rockyenv::sensor::EnvRequest request;
    request.band = band;
    request.sim_time = seconds;
    request.hours_utc = frame.hours_utc;
    const auto llh = simcore::geo::nativegeo::ecefToGeodetic(world.x,world.y,world.z);
    request.lat = llh.x;
    request.lon = llh.y;
    request.alt = llh.z;
    auto answer=service.answerAtmosphere(request);
    if(state.weather.enabled&&band.type!=rockyenv::sensor::BandType::TV&&rockyenv::sensor::irSpectralOn()) {
        const auto w=state.weather.sample(seconds);
        const double lo=std::round(band.lambda_min*1.e12)*.001,hi=std::round(band.lambda_max*1.e12)*.001;
        // Keep custom out-of-window instruments on their previous provider.
        if(hi>lo&&((lo>=1000&&hi<=3000)||(lo>=3000&&hi<=5000)||(lo>=8000&&hi<=14000))) {
            answer.spectral_path=infraredColumn(w,1.,state.anchor.alt_m,lo,hi,state.weather.keys.empty());
            answer.sigma_per_km=sampleColumn(answer.spectral_path,request.alt-state.anchor.alt_m,1000).first;
            answer.thermal_air_delta_k=w.temperature-293.15;
            answer.thermal_wetness=w.wetness;
        }
    }
    return answer;
}

} // namespace vsgraysim::earth
