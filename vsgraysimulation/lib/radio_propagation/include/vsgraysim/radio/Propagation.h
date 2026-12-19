#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vsgraysim::radio {

inline constexpr double lightSpeedMetresPerSecond=299792458.;

using Values=std::map<std::string,double,std::less<>>;

struct Input {
    std::string_view key, unit;
    double minimum, maximum, example;
};

struct Observable {
    std::string_view key, unit;
};

struct Model {
    std::string_view id, recommendation, section, title, source, scope;
    std::vector<Input> inputs;
    Observable primary;
    std::vector<Observable> diagnostics;
    bool terrainProfile=false;
};

enum class RadioClimateZone { sea=1, coastalLand=3, inland=4 };

struct TerrainProfileSample {
    double distanceKm, elevationMslM, clutterHeightM;
    RadioClimateZone zone;
};

struct Evaluation {
    std::string_view status;
    std::optional<double> value;
    Values diagnostics;
};

const std::vector<Model>& models();
const Model* findModel(std::string_view id);
Evaluation evaluate(std::string_view id,const Values& inputs,
    const std::vector<TerrainProfileSample>& profile={});

} // namespace vsgraysim::radio
