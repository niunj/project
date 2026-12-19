#pragma once

#include <nlohmann/json.hpp>
#include <array>
#include <cmath>
#include <optional>

namespace vsgraysim::model_sdk {

struct StudioLamp {
    double azimuthDeg;
    double elevationDeg;
    double irradiance;
};

inline constexpr std::array studioLamps{
    StudioLamp{125., 50., 260.}, StudioLamp{215., 28., 105.}, StudioLamp{325., 57., 175.}};

inline std::optional<nlohmann::json> validateModelExperiment(const nlohmann::json& experiment) {
    using Json=nlohmann::json;
    if (!experiment.is_object() || !experiment.contains("mode") || !experiment.at("mode").is_string()) return {};
    const auto& mode=experiment.at("mode");
    const auto bounded=[](const Json& object,const char* key,double minimum,double maximum) {
        if (!object.contains(key) || !object.at(key).is_number()) return false;
        const double value=object.at(key).get<double>();
        return std::isfinite(value) && value>=minimum && value<=maximum;
    };
    if (mode=="electromagnetic") {
        if (!experiment.contains("chamber") || !experiment.at("chamber").is_boolean()) return {};
        return Json{{"mode",mode},{"chamber",experiment.at("chamber")}};
    }
    if (mode=="dynamics") {
        if (!bounded(experiment,"azimuth_deg",0.,360.) || !bounded(experiment,"wind_mps",0.,80.) ||
            !experiment.contains("jet") || !experiment.at("jet").is_boolean()) return {};
        return Json{{"mode",mode},{"azimuth_deg",experiment.at("azimuth_deg")},
            {"wind_mps",experiment.at("wind_mps")},{"jet",experiment.at("jet")}};
    }
    if (mode=="optical") {
        if (!experiment.contains("lamps") || !experiment.at("lamps").is_array() ||
            experiment.at("lamps").size()!=studioLamps.size()) return {};
        Json lamps=Json::array();
        for (const auto& lamp : experiment.at("lamps")) {
            if (!lamp.is_object() || !bounded(lamp,"azimuth_deg",0.,360.) ||
                !bounded(lamp,"elevation_deg",-85.,85.) || !bounded(lamp,"irradiance_w_m2",0.,1500.) ||
                !lamp.contains("enabled") || !lamp.at("enabled").is_boolean()) return {};
            lamps.push_back({{"enabled",lamp.at("enabled")},{"azimuth_deg",lamp.at("azimuth_deg")},
                {"elevation_deg",lamp.at("elevation_deg")},{"irradiance_w_m2",lamp.at("irradiance_w_m2")}});
        }
        return Json{{"mode",mode},{"lamps",lamps}};
    }
    if (mode=="infrared") return Json{{"mode",mode}};
    return {};
}
}
