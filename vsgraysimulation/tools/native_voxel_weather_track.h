#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>

#include <istream>
#include <ostream>
#include <string_view>

namespace vsgraysim::capture {

inline constexpr std::string_view weatherTrackFormat="native-weather-track-v1";

struct WeatherSample {
    double seconds=0.;
    render::NativeSceneWeather weather;
    std::array<double,2> windTravelEastNorthM{};
};

inline std::istream& operator>>(std::istream& in, WeatherSample& sample) {
    auto& weather=sample.weather;
    auto& date=weather.utcDate;
    return in>>sample.seconds>>date[0]>>date[1]>>date[2]>>weather.utcHours
        >>weather.cloudCover>>weather.rainMmHour>>weather.snowMmHour>>weather.humidity
        >>weather.windSpeedMps>>weather.windAzimuthDegrees>>weather.visibilityM>>weather.cloudBaseM>>weather.cloudTopM
        >>weather.surfaceWetness>>weather.snowCover>>weather.fogHeightM>>weather.overcast>>weather.lightningActivity
        >>sample.windTravelEastNorthM[0]>>sample.windTravelEastNorthM[1];
}

inline std::ostream& operator<<(std::ostream& out, const WeatherSample& sample) {
    const auto& weather=sample.weather;
    const auto& date=weather.utcDate;
    return out<<sample.seconds<<' '<<date[0]<<' '<<date[1]<<' '<<date[2]<<' '<<weather.utcHours
        <<' '<<weather.cloudCover<<' '<<weather.rainMmHour<<' '<<weather.snowMmHour<<' '<<weather.humidity
        <<' '<<weather.windSpeedMps<<' '<<weather.windAzimuthDegrees<<' '<<weather.visibilityM
        <<' '<<weather.cloudBaseM<<' '<<weather.cloudTopM<<' '<<weather.surfaceWetness<<' '<<weather.snowCover
        <<' '<<weather.fogHeightM<<' '<<weather.overcast<<' '<<weather.lightningActivity
        <<' '<<sample.windTravelEastNorthM[0]<<' '<<sample.windTravelEastNorthM[1];
}

}
