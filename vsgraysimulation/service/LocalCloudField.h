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
    // Keep at most one immutable display volume in flight. publish() is a
    // barrier by default, including pause, single step and shutdown.
    void stageDisplay();
    nlohmann::json checkpoint(const std::filesystem::path& file);
    void restore(const std::filesystem::path& file,const nlohmann::json& meta,const CloudTick& state);
    const nlohmann::json& publish(bool allowPending=false);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
