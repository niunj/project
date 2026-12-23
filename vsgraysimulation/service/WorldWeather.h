#pragma once
#include <vsgraysim/earth/SceneWeather.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

namespace vsgraysim::service::weather {
using Json=nlohmann::json;
using Weather=earth::SceneWeather;

// Only the owner of the run may supply an intervention. Never accept a whole
// scene edit, a client tick or a UTC epoch through this command.
inline void validate(const Json& args) {
    if(!args.is_object() || !(args.contains("preset")||args.contains("temperature_c")||args.contains("utc_seconds")))
        throw std::invalid_argument("需要天气、气温或 UTC 时刻");
    for(const auto& [key,v]:args.items()){
        if(key=="utc_seconds"){
            if(!v.is_number_integer()||v<0||v>=86400)throw std::invalid_argument("UTC 时刻超出当天范围");
        }else if(key=="preset"){
            if(!v.is_string())throw std::invalid_argument("无效天气");
            Weather::preset(v.get<std::string>());
        }else if(key=="temperature_c"||key=="duration_s"){
            if(!v.is_number()||!std::isfinite(v.get<double>())||
               (key=="temperature_c"?(v< -80.||v>60.):(v<0.||v>3600.)))
                throw std::invalid_argument("气温应在 -80 至 60 °C，过渡时间应在 0 至 3600 秒");
        }else throw std::invalid_argument("不支持的环境字段");
    }
}

inline std::string classify(const earth::SceneWeatherState& s){
    if(s.lightningActivity>.5)return "thunderstorm";
    if(s.snow>0)return s.snow<1?"light_snow":s.snow<4?"snow":"heavy_snow";
    if(s.rain>0)return s.rain<3?"light_rain":s.rain<15?"rain":"heavy_rain";
    if(s.visibility<1000)return "fog";
    if(s.overcast>.7)return "overcast";
    if(s.cover>.35)return "cloudy";
    return "clear";
}

// Rebase the environment only. Elapsed simulation time, sampled motion
// and weather histories keep their original monotonic time domain.
inline Json retime(Json origin,double now,int seconds){
    const auto current=earth::sceneUtc(origin,now);
    origin.update({{"year",current.year},{"month",current.month},{"day",current.day},{"hours_utc",seconds/3600.}});
    const auto epoch=earth::sceneUtc(origin,-now);
    origin.update({{"year",epoch.year},{"month",epoch.month},{"day",epoch.day},{"hours_utc",epoch.hours}});
    return origin;
}

// The history stays in SceneWeather so recovery, wind travel, surface
// accumulation and display use the same simulation-time interpolation.
inline Weather intervene(Weather w,double now,const Json& args) {
    validate(args);
    if(!args.contains("preset")&&!args.contains("temperature_c"))return w;
    const auto current=w.sample(now);
    auto target=args.contains("preset")?Weather::preset(args.at("preset").get<std::string>()):current;
    if(args.contains("temperature_c"))target.temperature=args.at("temperature_c").get<double>()+273.15;
    w.enabled=true;
    w.surfaceAccumulation=true;
    target.wetness=current.wetness;
    target.snowCover=current.snowCover;
    while(!w.keys.empty()&&w.keys.back().seconds>=now)w.keys.pop_back();
    if(!w.keys.empty()&&w.keys.back().seconds+w.keys.back().duration>now){
        w.keys.back().duration=now-w.keys.back().seconds;
        w.keys.back().state=current;
    }
    const double duration=args.value("duration_s",0.);
    if(duration>0){
        // Replacing an immediate intervention at the same paused step must
        // begin from the displayed sample, including its air temperature.
        if(now==0)w.initial=current;
        else if(Weather::encodeState(w.sample(now))!=Weather::encodeState(current)){
            const double start=std::nextafter(now,0.);
            if(w.keys.empty()||w.keys.back().seconds+w.keys.back().duration<=start)
                w.keys.push_back({start,0.,current});
        }
    }
    w.keys.push_back({now,duration,target});
    return Weather::load(w.encode());
}

inline Json describe(const Weather& w,double now,uint64_t revision){
    const auto current=w.sample(now);
    auto report=Weather::encodeState(current);
    report["preset"]=classify(current);
    report["revision"]=std::to_string(revision);
    report["enabled"]=w.enabled;
    report["remaining_s"]=0.;
    if(w.surfaceAccumulation){
        const auto surface=w.surface(now);
        report["surface_wetness"]=surface.wetness;
        report["snow_cover"]=surface.snowCover;
    }
    for(const auto& key:w.keys)if(key.seconds<=now && now<key.seconds+key.duration){
        report["remaining_s"]=key.seconds+key.duration-now;
        report["target_preset"]=classify(key.state);
        report["target_temperature_k"]=key.state.temperature;
    }
    return report;
}
}
