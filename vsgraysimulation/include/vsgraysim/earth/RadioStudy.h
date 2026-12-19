#pragma once

#include <nlohmann/json_fwd.hpp>
#include <string>

namespace vsgraysim::earth { struct VoxelSceneSnapshot; }

namespace vsgraysim::tools {

nlohmann::json radarProfile(const earth::VoxelSceneSnapshot&,const nlohmann::json& link);
nlohmann::json radioStudy(const earth::VoxelSceneSnapshot&,const std::string& scene,
    const nlohmann::json& request,bool includeCurves=true);

}
