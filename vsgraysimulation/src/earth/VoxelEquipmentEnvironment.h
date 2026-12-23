#pragma once

#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/earth/SceneWeather.h>
#include <rocky_env/SensorAtmosphere.h>
#include <simcore/NativeGeodesy.h>
#include <algorithm>
#include "ScientificAtmosphere.h"
#include <vsgraysim/render/NativeCloud.h>

namespace vsgraysim::earth {

// Keep one stable, aperture-relative 64-object UBO on both receiver paths.
// A deck can contain hundreds of objects. Prefer nearby banks with high
// angular coverage, then preserve authored order for reproducible integration.
inline std::vector<const render::NativeCloudObject*> sensorClouds(const render::NativeCloudView& field,
                                                                 const glm::dvec3& eye){
    const std::array axes{field.east,field.up,field.north};
    glm::dvec3 local(0.);
    for(unsigned r=0;r<3;++r)for(unsigned c=0;c<3;++c)
        local[r]+=axes[r][c]*(eye[c]-field.origin[c]);
    std::vector<const render::NativeCloudObject*> selected;
    for(const auto& o:field.objects)if(o.centerAndDensity[3]>0)selected.push_back(&o);
    if(selected.size()>64){
        auto score=[&](const auto* o){
            const auto& c=o->centerAndDensity;
            const double d=glm::length(local-glm::dvec3(c[0],c[1],c[2]));
            return d/std::max(1.f,o->radiiAndReach[3]);
        };
        std::stable_sort(selected.begin(),selected.end(),[&](auto a,auto b){return score(a)<score(b);});
        selected.resize(64);
        std::sort(selected.begin(),selected.end());
    }
    return selected;
}

// Integral of a first-order surface over each recorded air-temperature
// ramp. Replaying a sample or changing a camera's cadence cannot change it.
inline double surfaceAir(const SceneWeather& weather,double time,double tau){
    double surface=weather.initial.temperature,air=surface,last=0;
    for(const auto& k:weather.keys){
        if(time<k.seconds)break;
        surface=air+(surface-air)*std::exp(-(k.seconds-last)/tau);
        const double dt=std::min(k.duration,time-k.seconds);
        if(dt>0){
            const double slope=(k.state.temperature-air)/k.duration;
            const double step=-std::expm1(-dt/tau);
            surface+=(air-surface)*step+slope*(dt-tau*step);
        }
        if(dt<k.duration)return surface;
        air=k.state.temperature;last=k.seconds+dt;
    }
    return air+(surface-air)*std::exp(-(time-last)/tau);
}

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
        frame.precipitation = weather.precipitation();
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
