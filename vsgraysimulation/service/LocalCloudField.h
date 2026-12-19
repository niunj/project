#pragma once
#include <filesystem>
#include <memory>
#include <vsgraysim/earth/SceneWeather.h>
#include <optional>

namespace vsgraysim::service {
// Immutable inputs only. No retained scene, geometry or viewport handle.
struct CloudTick {
    uint64_t tick;
    double seconds;
    std::optional<earth::SceneWeatherState> weather;
};
// Simulation-thread owner. Advance only from the world clock, publish only
// when a status snapshot is requested. Reads never advance the field.
class LocalCloudField {
public:
    LocalCloudField(const CloudTick&, const nlohmann::json& clouds,
                    std::filesystem::path directory, std::string generation);
    ~LocalCloudField();
    void advance(const CloudTick&);
    const nlohmann::json& publish();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
