#pragma once
#include <vsgraysim/nature/SurfaceSystems.h>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace vsgraysim::adapters {
// JSON lives at the boundary. The nature runtime only sees validated SI data.
inline nature::Profile natureProfile(const nlohmann::json& json) {
    using namespace nature;
    if(!json.is_object())throw std::invalid_argument("nature profile must be an object");
    Profile profile;
    auto& [water,ground,plants]=profile;
    if(json.contains("water")) {
        const auto& j=json.at("water");
        const auto type=j.value("body","ocean");
        if(type=="lake")water.body=WaterBody::Lake;
        else if(type=="river")water.body=WaterBody::River;
        else if(type!="ocean")throw std::invalid_argument("unknown water body: "+type);
        water.suspendedMatterPerM=j.value("extinction_per_m",water.suspendedMatterPerM);
        water.breaking=j.value("breaking",water.breaking);
        water.fetchM=j.value("fetch_m",water.fetchM);
        if(j.contains("current_xz_mps")) {
            const auto& velocity=j.at("current_xz_mps");
            if(!velocity.is_array()||velocity.size()!=2)throw std::invalid_argument("invalid water current");
            water.currentMps=velocity.get<std::array<float,2>>();
        }
        water.caustics=j.value("caustics",water.caustics);
    }
    if(json.contains("terrain")) {
        const auto& j=json.at("terrain");
        ground.heightBlend=j.value("height_blend",ground.heightBlend);
        ground.relief=j.value("relief",ground.relief);
        ground.wetMarginM=j.value("wet_margin_m",ground.wetMarginM);
    }
    if(json.contains("vegetation")) {
        const auto& j=json.at("vegetation");
        plants.transmission=j.value("transmission",plants.transmission);
        plants.flexibility=j.value("flexibility",plants.flexibility);
        plants.shelter=j.value("shelter",plants.shelter);
    }
    validate(profile);
    return profile;
}
}
