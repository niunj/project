#pragma once
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
namespace scene_deployment {
// Keep hashes of existing publications stable. Only plans using additional
// entries depend on the extension; an extension cannot override a base model.
inline void extendCoast(nlohmann::json& catalog,const std::filesystem::path& base){
    if(base.filename()!="catalog.json")return;
    std::ifstream input(base.parent_path()/"coastal-additions.json");
    if(!input)return;
    const auto additions=nlohmann::json::parse(input);
    for(auto key:{"models","sensors"})
        for(const auto& [id,entry]:additions.at(key).items())
            if(!catalog.at(key).contains(id)){
                if(entry.contains("base_model")){
                    auto model=catalog.at("models").at(entry.at("base_model").get<std::string>());
                    model["source"]["source_atlas_tile_texels"]=entry.at("source_atlas_tile_texels");
                    if(entry.contains("surface_detail"))model["source"]["surface_detail"]=entry.at("surface_detail");
                    catalog[key][id]=std::move(model);
                }else catalog[key][id]=entry;
            }
}
}
