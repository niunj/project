#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace vsgraysim::adapters {

inline std::shared_ptr<const render::NativeWaterAppearance> readWaterAppearance(const std::filesystem::path& path) {
    using Appearance=render::NativeWaterAppearance;
    std::ifstream input(path);
    if(!input)throw std::runtime_error("cannot open water appearance: "+path.string());
    const auto manifest=nlohmann::json::parse(input);
    if(manifest.at("format")!="vsgraysim-water-appearance-v1"||manifest.at("grid_size")!=Appearance::gridSize)
        throw std::invalid_argument("unsupported water appearance grid");
    auto profile=std::make_shared<Appearance>();
    profile->boundsXZ=manifest.at("bounds_xz_m").get<std::array<float,4>>();
    profile->anchor=manifest.at("anchor").get<std::array<double,4>>();
    profile->reflectanceRange=manifest.value("reflectance_range",.08f);
    const auto [west,north,east,south]=profile->boundsXZ;
    const auto finite=[](auto value){return std::isfinite(value);};
    if(!std::all_of(profile->boundsXZ.begin(),profile->boundsXZ.end(),finite)||
       !std::all_of(profile->anchor.begin(),profile->anchor.end(),finite)||west>=east||north>=south||
       !finite(profile->reflectanceRange)||profile->reflectanceRange<=0.f||profile->reflectanceRange>.32f)
        throw std::invalid_argument("invalid water appearance chart");
    const auto& pixels=manifest.at("rgba8");
    if(!pixels.is_array()||pixels.size()!=profile->texels.size())
        throw std::invalid_argument("invalid water appearance pixel count");
    for(size_t index=0;index<profile->texels.size();++index) {
        const auto& pixel=pixels[index];
        if(!pixel.is_number_unsigned()||pixel.get<uint64_t>()>UINT32_MAX)
            throw std::invalid_argument("invalid water appearance RGBA8 value");
        profile->texels[index]=pixel.get<uint32_t>();
    }
    return profile;
}

}
