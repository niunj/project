#pragma once

#include <nlohmann/json.hpp>
#include <string_view>

namespace vsgraysim::gui {

enum class PlatformDomain { Air, Sea, Ground };

inline PlatformDomain platformDomain(const nlohmann::json& sample) {
    if(sample.contains("surface_motion")||sample.contains("submersible_motion"))return PlatformDomain::Sea;
    for (const char* field : {"category", "kind", "model_id"}) {
        const auto value = sample.find(field);
        if (value == sample.end() || !value->is_string()) continue;
        const std::string_view kind = value->get_ref<const std::string&>();
        if (kind == "NavalVessel" || kind == "ship" || kind == "boat" || kind == "vessel" || kind == "naval_vessel" ||
            kind == "surface-vessel" || kind == "survey-vessel" || kind == "cg57" ||
            kind == "submarine" || kind == "submersible" || kind == "alvin" || kind == "cc0-diesel-submarine")
            return PlatformDomain::Sea;
        if (kind == "GroundVehicle" || kind == "tank" || kind == "ground_vehicle" || kind == "vehicle" ||
            kind == "ground-vehicle" || kind == "m1a2" || kind == "mercedes-amg-g63")
            return PlatformDomain::Ground;
    }
    return PlatformDomain::Air;
}

}
