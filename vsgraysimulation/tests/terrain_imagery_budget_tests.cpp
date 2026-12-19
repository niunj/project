#include <vsgraysim/terrain/TerrainImageryStream.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace vsgraysim::render;

int main(int argc,char** argv) try {
    if(argc!=2)throw std::invalid_argument("expected a coastal roam manifest");
    const std::filesystem::path path(argv[1]);
    if(!std::filesystem::is_regular_file(path))return 77;
    const auto config=nlohmann::json::parse(std::ifstream(path));
    const auto asset=[&](const char* key){return path.parent_path()/config.at(key).get<std::string>();};
    if(!std::filesystem::is_regular_file(asset("voxel"))||
       !std::filesystem::is_regular_file(asset("terrain_imagery_tiers")))return 77;
    const auto seed=readNativeVoxelScene(asset("voxel"));
    vsgraysim::terrain::TerrainImageryStream stream(seed,asset("terrain_imagery_tiers"));
    const auto manifest=nlohmann::json::parse(std::ifstream(asset("terrain_imagery_tiers")));
    const auto& camera=config.at("viewpoints").at(1);
    auto view=nativePerspectiveView(camera.at("eye_m").get<NativeVec3>(),camera.at("target_m").get<NativeVec3>(),
                                    .925025f,16.f/9.f,.1f,5.e7f);
    constexpr uint64_t MiB=1u<<20;
    const auto sample=[&](uint64_t allowance,bool asynchronous=false) {
        auto frame=seed;
        auto result=stream.apply(frame,view,1920,1080,asynchronous,allowance);
        if(result.selectedBytes>result.budgetBytes||result.budgetBytes>allowance||result.failedPages||
           result.cacheBytes>320*MiB)throw std::runtime_error("colour residency limit exceeded or decode failed");
        for(const auto& d:frame.draws)if(d.terrain&&d.texture!=UINT32_MAX&&!frame.textures.at(d.texture))
            throw std::runtime_error("missing terrain page during a budget change");
        return result;
    };
    {
        auto a=stream.createView(),b=stream.createView();
        auto first=seed,second=seed;
        const auto one=a->apply(first,view,960,540,false,96*MiB);
        const auto two=b->apply(second,view,960,540,false,96*MiB);
        if(!one.selectedBytes||one.selectedBytes!=two.selectedBytes)
            throw std::runtime_error("sibling cameras disagree on the same coverage");
        for(size_t i=0;i<seed.draws.size();++i)if(seed.draws[i].terrain) {
            const auto ta=first.draws.at(i).texture,tb=second.draws.at(i).texture;
            if(ta!=UINT32_MAX&&first.textures.at(ta)!=second.textures.at(tb))
                throw std::runtime_error("duplicate imagery decode across cameras");
        }
        if(manifest.contains("surface_detail_path")) {
            const auto atlas=[](const NativeVoxelScene& scene){
                const NativeTexturePage* shared=nullptr;
                for(const auto& draw:scene.draws)if(draw.terrain&&draw.groundMaterialDetail==5) {
                    const auto* image=scene.textures.at(draw.emissiveTexture).get();
                    if(!image||image->width!=2176||image->height!=2176||
                       image->encoding!=NativeTextureEncoding::Linear||(shared&&shared!=image))
                        throw std::runtime_error("invalid or duplicated terrain detail binding");
                    shared=image;
                }
                return shared;
            };
            if(!atlas(first)||atlas(first)!=atlas(second))
                throw std::runtime_error("views did not share the surface detail atlas");
        }
        auto cold=seed;
        if(b->apply(cold,view,960,540,true,0).selectedBytes)
            throw std::runtime_error("sibling failed to evict pages");
        for(const auto& draw:cold.draws)if(draw.groundMaterialDetail==5)
            throw std::runtime_error("bound optional high detail under zero budget");
        auto retained=seed;
        if(a->apply(retained,view,960,540,true,96*MiB).selectedBytes!=one.selectedBytes)
            throw std::runtime_error("camera pressure leaked into a sibling");
    }
    const auto warm=sample(192*MiB);
    if(!warm.selectedBytes||sample(192*MiB,true).reboundBytes)
        throw std::runtime_error("fixed view did not reuse warm colour pages");
    const auto original=view;
    view=nativePerspectiveView({0,100,0},{0,400,-1},.925025f,16.f/9.f,.1f,5.e7f);
    for(unsigned i=0;i<48;++i)sample(192*MiB,true);
    view=original;
    const auto returned=sample(192*MiB,true);
    if(returned.selectedBytes!=warm.selectedBytes||returned.pendingPages)
        throw std::runtime_error("short camera excursion demoted resident imagery");
    const auto pressure=sample(0,true);
    if(pressure.selectedBytes||!pressure.lowPages)throw std::runtime_error("lost proxy coverage under pressure");
    uint64_t prior=0;
    for(unsigned i=0;i<12;++i) {
        const auto current=sample(192*MiB,true);
        if(current.budgetBytes!=prior+16*MiB)throw std::runtime_error("unexpected recovery rate");
        prior=current.budgetBytes;
    }
    const auto restored=sample(192*MiB);
    if(restored.selectedBytes!=warm.selectedBytes||sample(192*MiB,true).reboundBytes)
        throw std::runtime_error("colour pages did not settle after recovery");
    std::cout<<"Warm/restored colour bytes "<<warm.selectedBytes<<", proxy pages "<<pressure.lowPages<<'\n';
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
