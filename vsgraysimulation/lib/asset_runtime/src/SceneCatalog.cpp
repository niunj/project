#include <vsgraysim/engine/Resources.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <algorithm>
#include <cctype>
#include <set>
#include <stdexcept>

namespace vsgraysim::sdk {
namespace {
namespace fs=std::filesystem;
using Json=nlohmann::json;
struct Project {
    std::set<std::pair<std::string,fs::path>> entries;
    void visit(const fs::path& file,const std::string& kind,unsigned depth=0){
        if(depth>8||entries.size()>100000)throw std::invalid_argument("resource manifest limit");
        const auto path=fs::canonical(file);
        if(!entries.emplace(kind,path).second||path.extension()!=".json")return;
        if(kind!="scene"&&kind!="roam"&&kind!="topic"&&kind!="tiles"&&kind!="map"&&
           kind!="woodland"&&kind!="facades"&&kind!="procedural")return;
        if(fs::file_size(path)>(128ull<<20))throw std::invalid_argument("oversize project manifest");
        auto doc=Json::parse(std::ifstream(path));
        const auto dir=path.parent_path();
        auto add=[&](const Json& obj,const char* key,const std::string& role){
            auto it=obj.find(key);
            if(it==obj.end()||!it->is_string())return;
            auto ref=it->get<std::string>();
            if(ref.empty()||ref.find("://")!=std::string::npos||ref.find('{')!=std::string::npos)return;
            auto child=dir/ref;
            if(fs::is_regular_file(child))visit(child,role,depth+1);
        };
        if(kind=="topic")add(doc,"scene","scene");
        if(kind=="scene"){
            for(auto& obj:doc["objects"]){
                if(!obj.contains("source"))continue;
                auto& s=obj["source"];
                add(s,"map","map");
                if(s.contains("sea_surface_mask"))add(s["sea_surface_mask"],"map","map");
                add(s,"path",obj.value("role","")=="structure"?"building":"model");
            }
            if(path.filename()=="detail.vscene.json"&&fs::is_regular_file(dir/"roam.json"))
                visit(dir/"roam.json","roam",depth+1);
        }
        if(kind=="roam"){
            add(doc,"voxel","voxel.archive");add(doc,"terrain_imagery_tiers","tiles");
            add(doc,"water_appearance","water");
        }
        if(kind=="map")for(auto& l:doc["layers"])
            add(l,"uri",l.value("type","")=="GDALElevation"?"dem":"imagery");
        if(kind=="tiles"){
            for(auto& t:doc["assets"]){
                for(auto k:{"path","low_path","detail_path","medium_path"})add(t,k,"imagery");
                for(auto k:{"ground_orm_path","ground_boundary_path","biome_weights_path"})add(t,k,"terrain.mask");
                if(t.contains("vegetation"))add(t["vegetation"],"path","grass");
            }
            add(doc,"turf_microstructure_path","grass");add(doc,"surface_detail_path","material");
            add(doc,"tree_observations_path","tree");add(doc,"display_crowns_path","tree");
            add(doc,"woodland_path","woodland");add(doc,"procedural_world","procedural");
            add(doc,"facade_relief","facades");
            if(doc.contains("survey_ring"))for(auto& side:doc["survey_ring"]["sides"]){
                add(side,"colour","imagery");add(side,"heights","dem");
            }
        }
        if(kind=="facades")for(auto& shell:doc["shells"])add(shell,"atlas","material");
        if(kind=="woodland"){add(doc,"color","tree");add(doc,"material","material");}
        if(kind=="procedural")for(auto& m:doc["materials"])add(m,"albedo","material");
    }
};
}
void Resources::indexLibrary(const fs::path& root){
    if(!enabled())return;
    std::vector<ResourceSource> batch;
    const std::set<std::string> meshes{".obj",".fbx",".glb",".gltf",".usd",".usda",".usdc",".ply",".stl",".dae"};
    const std::set<std::string> images{".png",".jpg",".jpeg",".dds",".ktx2",".exr",".hdr",".webp"};
    for(auto it=fs::recursive_directory_iterator(root);it!=fs::recursive_directory_iterator();++it){
        const auto& path=it->path();
        if(it->is_symlink())continue;
        if(path.filename().string().front()=='.'){
            if(it->is_directory())it.disable_recursion_pending();
            continue;
        }
        if(!it->is_regular_file())continue;
        auto name=path.lexically_relative(root).generic_string();
        std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return char(std::tolower(c));});
        auto ext=fs::path(name).extension().string();
        auto has=[&](const char* word){return name.find(word)!=std::string::npos;};
        std::string role;
        if(ext==".vxdraw")role="voxel.archive";
        else if(ext==".mtl"||ext==".mtlx")role="material";
        else if(ext==".tif"||ext==".tiff")role=has("ellipsoid")||has("elevation")?"dem":"raster";
        else if(meshes.count(ext)||images.count(ext)){
            if(has("grass")||has("meadow")||has("turf"))role="grass";
            else if(has("tree")||has("woodland")||has("forest"))role="tree";
            else if(images.count(ext))role="texture";
            else if(has("building")||has("hangar")||has("apartment"))role="building";
            else role="model";
        }else if(has(".vscene.json"))role="scene";
        else if(has(".topic.json"))role="topic";
        else if(ext==".geojson")role="vector";
        else continue;
        batch.push_back({role,path});
        if(batch.size()==256){index(batch);batch.clear();}
    }
    if(!batch.empty())index(batch);
}
void Resources::indexScene(const fs::path& path){
    if(!enabled())return;
    Project project;
    const auto name=path.filename().string();
    project.visit(path,name=="roam.json"?"roam":name.find(".topic.json")!=std::string::npos?"topic":"scene");
    std::vector<ResourceSource> batch;
    for(auto& [kind,file]:project.entries)batch.push_back({kind,file});
    index(batch);
}
}
