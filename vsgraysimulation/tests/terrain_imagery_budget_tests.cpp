#include <vsgraysim/terrain/TerrainImageryStream.h>
#include <nlohmann/json.hpp>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <set>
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
        if(manifest.contains("facade_relief")&&!std::getenv("VSGRAYSIM_DISABLE_FACADE_RELIEF")) {
            size_t parts=0;
            for(size_t i=0;i<first.draws.size();++i) {
                const auto& d=first.draws[i];
                if(d.detail!=NativeSurfaceDraw::Detail::FacadeRelief)continue;
                const auto& other=second.draws.at(i);
                if(d.object!=other.object||first.geometry.at(d.geometry)!=second.geometry.at(other.geometry)||
                   (d.texture!=UINT32_MAX&&first.textures.at(d.texture)!=second.textures.at(other.texture)))
                    throw std::runtime_error("duplicate facade pages between cameras");
                ++parts;
            }
            if(!parts||seed.solids.size()!=first.solids.size())
                throw std::runtime_error("missing facade relief or change in occupied objects");
            const auto recipe=asset("terrain_imagery_tiers").parent_path()/manifest.at("facade_relief").get<std::string>();
            const auto assets=nlohmann::json::parse(std::ifstream(recipe));
            if(assets.contains("window_kit")) {
                auto detail=seed;
                auto local=stream.createView();
                auto close=nativePerspectiveView({-174,6.5f,156},{-181,5.9f,172},.907571f,16.f/9.f,.1f,5.e7f);
                local->apply(detail,close,1280,720,false,96*MiB);
                std::set<uint32_t> frames,charts;
                size_t windows=0;
                for(const auto& d:detail.draws) {
                    if(d.detail!=NativeSurfaceDraw::Detail::FacadeRelief||d.groundMaterialDetail!=6)continue;
                    ++windows;
                    frames.insert(d.geometry);
                    charts.insert(d.texture);
                    if(detail.textures.at(d.texture)->encoding!=NativeTextureEncoding::Srgb||
                       detail.textures.at(d.normalTexture)->encoding!=NativeTextureEncoding::Linear||
                       detail.textures.at(d.surfaceTexture)->encoding!=NativeTextureEncoding::Linear||
                       detail.geometry.at(d.geometry)->indices.size()<300)
                        throw std::runtime_error("invalid fitted window material or mesh");
                }
                if(frames.size()>2||windows<=frames.size()||charts.size()!=1)
                    throw std::runtime_error("missing or duplicated window assets");
                if(detail.radiancePatches.empty())throw std::runtime_error("missing local probe sources");
                const auto& kit=assets.at("window_kit");
                if(kit.contains("fittings")&&!kit.at("fittings").empty()) {
                    std::set<uint32_t> styles,trimCharts;
                    for(const auto& d:detail.draws) {
                        if(d.detail!=NativeSurfaceDraw::Detail::FacadeRelief||d.groundMaterialDetail<7)continue;
                        styles.insert(d.groundMaterialDetail);
                        if(d.groundMaterialDetail==7) {
                            if(!charts.contains(d.texture))throw std::runtime_error("door chart not shared");
                        } else trimCharts.insert(d.texture);
                    }
                    if(styles!=std::set<uint32_t>{7,8,9}||trimCharts.size()!=1||charts==trimCharts)
                        throw std::runtime_error("missing fitted modules or duplicated trim charts");
                }
                std::cout<<"windows "<<windows<<" shared meshes "<<frames.size()<<'\n';
            }
            auto removed=seed;
            for(auto& d:removed.draws)if(d.object.starts_with("building-"))d.object="unrelated-host";
            auto replacement=stream.createView();
            replacement->apply(removed,view,960,540,false,96*MiB);
            for(const auto& d:removed.draws)if(d.detail==NativeSurfaceDraw::Detail::FacadeRelief)
                throw std::runtime_error("orphan facade after removal");
        }
        if(manifest.contains("surface_detail_path")) {
            const auto natural=asset("terrain_imagery_tiers").parent_path()/
                std::filesystem::path(manifest.at("surface_detail_path").get<std::string>()).parent_path()/"natural-v1.png";
            const bool extended=manifest.contains("natural_detail_path")||std::filesystem::is_regular_file(natural);
            const unsigned height=extended?(manifest.contains("tree_observations_path")?5440:4352):2176;
            const auto atlas=[height](const NativeVoxelScene& scene){
                const NativeTexturePage* shared=nullptr;
                for(const auto& draw:scene.draws)if(draw.terrain&&draw.groundMaterialDetail==5) {
                    const auto* image=scene.textures.at(draw.emissiveTexture).get();
                    if(!image||image->width!=2176||image->height!=height||
                       image->encoding!=NativeTextureEncoding::Linear||(shared&&shared!=image))
                        throw std::runtime_error("invalid or duplicated terrain detail binding");
                    if(height==5440&&(!(draw.woodyProfile[0]>0)||!(draw.woodyProfile[1]>0)))
                        throw std::runtime_error("missing continuous stand coordinate transform");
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
        for(const auto& draw:cold.draws)if(draw.groundMaterialDetail==5||draw.detail==NativeSurfaceDraw::Detail::FacadeRelief)
            throw std::runtime_error("bound optional high detail under zero budget");
        auto retained=seed;
        if(a->apply(retained,view,960,540,true,96*MiB).selectedBytes!=one.selectedBytes)
            throw std::runtime_error("camera pressure leaked into a sibling");
    }
    {
        auto a=stream.createView(),b=stream.createView();
        auto first=seed,second=seed;
        const auto initial=a->apply(first,view,960,540,true,96*MiB);
        const auto joined=b->apply(second,view,960,540,true,96*MiB);
        if(!initial.pendingPages||!joined.mergedDecodes)
            throw std::runtime_error("sibling did not join the outstanding decode");
        std::cout<<"Shared decode requests "<<joined.mergedDecodes<<'\n';
    }
    {
        auto moving=stream.createView();
        unsigned predicted=0,hits=0,hints=0;
        // Drain issued jobs between observations without changing the
        // asynchronous LOD rules or relying on wall-clock sleeps.
        for(int i=0;i<22;++i){
            auto cameraX=-360.f+float(i)*12.f;
            auto camera=nativePerspectiveView({cameraX,126,305},{cameraX,0,305},.85f,1.f,.1f,5.e7f);
            auto frame=seed;
            auto stats=moving->apply(frame,camera,640,640,i!=0,96*MiB);
            moving->waitForDecodes();
            predicted+=stats.predictedPages;
            hits+=stats.predictedHits;
            hints+=stats.predictedGpuHints;
            if(stats.failedPages||stats.selectedBytes>stats.budgetBytes||stats.predictedPages>1)
                throw std::runtime_error("prediction exceeded streaming bounds");
        }
        std::cout<<"Predicted "<<predicted<<", GPU hints "<<hints<<", consumed "<<hits<<'\n';
        if(!predicted||!hits||!hints)throw std::runtime_error("coastal trajectory never consumed a prediction");
        auto afterCut=seed;
        if(moving->apply(afterCut,view,960,540,true,0).predictedPages)
            throw std::runtime_error("prefetch continued across a cut with no budget");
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
