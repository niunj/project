#pragma once
#include <vsgraysim/render/NativeVoxelScene.h>
#include <vsgraysim/scene_runtime/VegetationDraws.h>
#include <map>
#include <functional>
#include <mutex>
#include <vsgraysim/vegetation_runtime/Species.h>

namespace vsgraysim::terrain {
struct Crown {
    render::NativeVec3 root;
    float height,width,depth,base;
    uint32_t seed;
    bool shrub;
    std::string name;
    vegetation::Species species=vegetation::Species::Broadleaf;
    float shelter=0;
    // Horizontal first moment of competing crown area in the local chart.
    std::array<float,2> occluder{};
};
using Page=std::shared_ptr<const render::NativeGeometryPage>;
struct TreeModel {
    using Texture=std::shared_ptr<const render::NativeTexturePage>;
    struct Part { Page page; Texture albedo,surface; bool foliage; bool secondary=false; };
    std::once_flag ready;
    std::function<std::vector<Part>()> load;
    std::vector<Part> parts;
    const std::vector<Part>& get() {
        std::call_once(ready,[this]{parts=load();});
        return parts;
    }
};
struct GroundDetails {
    std::array<std::shared_ptr<TreeModel>,vegetation::speciesLibrary.size()> trees{},slices{};
    std::array<std::shared_ptr<TreeModel>,4> flora{};
    void resolveStands();
    std::vector<Crown> plants;
    std::shared_ptr<const render::NativeTexturePage> color,material;
    void readTrees(const std::filesystem::path&,const std::array<double,4>& anchor);
    void prepareShrubs(render::NativePlantCover&,const render::NativeTexturePage* boundary,const std::string& name);
    uint32_t drawPlants(render::NativeVoxelScene&,const render::NativeVoxelView&,unsigned width,unsigned height)const;
};
struct MeadowCache {
    using Cells=std::map<std::pair<int,int>,std::array<Page,5>>;
    Cells cells,mid;
    void clear(){cells.clear();mid.clear();}
    void append(const GroundDetails&,render::NativeVoxelScene&,const render::NativeVoxelView&,
                const render::NativePlantCover&,const render::NativeTexturePage&,const std::string&,unsigned,unsigned);
};
struct StoneCache {
    int x=0,z=0;
    std::weak_ptr<const render::NativeGeometryPage> source;
    render::NativeMatrix pose{};
    Page geometry,litter,mulch;
    void append(render::NativeVoxelScene&,size_t index,const render::NativeVec3& eye,
                const render::NativeTexturePage& boundary,const render::NativeTexturePage& surface,
                const GroundDetails* cover=nullptr,uint32_t atlas=UINT32_MAX);
};
}
