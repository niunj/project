#pragma once

#include <vsgraysim/render/NativeFoliage.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>

namespace vsgraysim::capture {

using FoliageBindings=std::map<std::string,render::NativeFoliageWind,std::less<>>;

inline FoliageBindings readFoliageBindings(const std::filesystem::path& path) {
    std::ifstream input(path);
    std::string version;
    if(!(input>>version)||version!="native-foliage-bindings-v1")
        throw std::invalid_argument("invalid native foliage bindings header");
    FoliageBindings bindings;
    for(std::string object;input>>object;) {
        render::NativeFoliageWind wind;
        if(!(input>>wind.pivot[0]>>wind.pivot[1]>>wind.pivot[2]>>wind.swayDegrees>>wind.flutterHz)||
           !std::all_of(wind.pivot.begin(),wind.pivot.end(),[](double p){return std::isfinite(p);})||
           !(wind.swayDegrees>=0.&&wind.swayDegrees<=35.)||!(wind.flutterHz>=0.&&wind.flutterHz<=12.)||
           bindings.size()>=10000||!bindings.emplace(std::move(object),wind).second)
            throw std::invalid_argument("invalid native foliage binding");
    }
    if(input.bad()||!input.eof()||bindings.empty())throw std::invalid_argument("incomplete native foliage bindings");
    return bindings;
}

inline void validateFoliageBindings(const render::NativeVoxelScene& scene,const FoliageBindings& bindings) {
    std::set<std::string_view> objects;
    for(const auto& draw:scene.draws)if(!draw.terrain)objects.insert(draw.object);
    for(const auto& solid:scene.solids)if(!solid.terrain)objects.insert(solid.object);
    for(const auto& [object,wind]:bindings) {
        (void)wind;
        if(!objects.contains(object))throw std::invalid_argument("foliage object missing from capture: "+object);
    }
}

inline void animateFoliage(render::NativeVoxelScene& scene,const FoliageBindings& bindings) {
    if(bindings.empty())return;
    const auto bend=[&](auto& object) {
        if(const auto wind=bindings.find(object.object);wind!=bindings.end())
            object.pose=render::nativeFoliagePose(object.pose,wind->second,object.object,scene.weather,
                scene.timeSeconds,scene.anchor[3]);
    };
    for(auto& draw:scene.draws)bend(draw);
    for(auto& solid:scene.solids)bend(solid);
}

// Load independently baked objects beside the retained georeferenced scene.
// The two archives keep their own reusable pages. Only page references in the
// capture scene need to be adjusted when the overlay is selected.
inline void appendObjectOverlay(render::NativeVoxelScene& scene,render::NativeVoxelScene overlay) {
    if(scene.anchor!=overlay.anchor||overlay.ocean||(overlay.draws.empty()&&overlay.solids.empty())||
       scene.geometry.size()+overlay.geometry.size()>=UINT32_MAX||
       scene.textures.size()+overlay.textures.size()>=UINT32_MAX)
        throw std::invalid_argument("invalid native object overlay");
    std::set<std::string_view> objects;
    for(const auto& draw:scene.draws)objects.insert(draw.object);
    for(const auto& solid:scene.solids)objects.insert(solid.object);
    const auto validate=[&](const auto& object) {
        if(object.terrain||objects.contains(object.object))
            throw std::invalid_argument("native object overlay overlaps existing scene: "+object.object);
    };
    for(const auto& draw:overlay.draws)validate(draw);
    for(const auto& solid:overlay.solids)validate(solid);

    const auto geometry=uint32_t(scene.geometry.size()),textures=uint32_t(scene.textures.size());
    scene.geometry.insert(scene.geometry.end(),overlay.geometry.begin(),overlay.geometry.end());
    scene.textures.insert(scene.textures.end(),overlay.textures.begin(),overlay.textures.end());
    for(auto& draw:overlay.draws) {
        draw.geometry+=geometry;
        for(auto& lod:draw.lod)if(lod.geometry!=UINT32_MAX)lod.geometry+=geometry;
        for(auto* index:{&draw.texture,&draw.normalTexture,&draw.surfaceTexture,&draw.emissiveTexture})
            if(*index!=UINT32_MAX)*index+=textures;
        scene.draws.push_back(std::move(draw));
    }
    for(auto& solid:overlay.solids)scene.solids.push_back(std::move(solid));
}

}
