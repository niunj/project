#pragma once
#include <filesystem>
#include <nlohmann/json.hpp>
#include <optional>

namespace vsgraysim::engine { class IViewService; }
namespace vsgraysim::viewport3d {
class ViewportConfig;

// Region map inputs and the planet's geodetic catalog have different scopes.
// Keep that distinction for both interactive and offscreen camera hosts.
class NativeViewEnvironment {
public:
    void apply(engine::IViewService&,const ViewportConfig&,bool globeOnly=false);
    const nlohmann::json& localSources() const {return local_;}
private:
    nlohmann::json local_=nlohmann::json::object();
    std::string requested_;
    std::optional<std::filesystem::path> catalog_;
};
}
