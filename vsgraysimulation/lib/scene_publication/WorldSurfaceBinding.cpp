#include "WorldSurfaceBinding.h"
#include <vsgraysim/world/WorldAssets.h>
#include <vsgraysim/adapters/WaterAppearance.h>
#include <vsgraysim/render/VoxelTaskScheduler.h>
#include <fstream>
#include <mutex>

namespace vsgraysim::earth {
namespace {
struct SurfaceAssets {
    std::unique_ptr<terrain::TerrainImageryStream> imagery;
    std::shared_ptr<const render::NativeWaterAppearance> water;
    float shoreFloor=0;
    std::string error;
};
SurfaceAssets openSurfaces(const std::filesystem::path& path,const render::NativeVoxelScene& seed) {
    std::ifstream input(path);
    if(!input)throw std::runtime_error("cannot read world assets: "+path.string());
    const auto doc=nlohmann::json::parse(input);
    SurfaceAssets result;
    if(doc.contains("water_appearance"))try {
        auto water=adapters::readWaterAppearance(path.parent_path()/doc.at("water_appearance").get<std::string>());
        if(water->anchor!=seed.anchor)throw std::invalid_argument("water appearance chart mismatch");
        result.water=std::move(water);
    } catch(const std::exception& e) {result.error=e.what();}
    if(doc.contains("terrain_imagery_tiers"))try {
        result.imagery=std::make_unique<terrain::TerrainImageryStream>(seed,
            path.parent_path()/doc.at("terrain_imagery_tiers").get<std::string>());
    } catch(const std::exception& e) {
        if(!result.error.empty())result.error+=" / ";
        result.error+=e.what();
    }
    // This is a render-only approximation of the unsurveyed sea floor.
    // Only trust it after validating this manifest against the source chart.
    if(result.water||result.imagery) {
        result.shoreFloor=doc.value("estimated_shore_floor_cutoff_m",0.f);
        if(!std::isfinite(result.shoreFloor)||result.shoreFloor<0.f)
            throw std::invalid_argument("invalid estimated shore floor cutoff");
    }
    return result;
}
}
struct WorldSurfaceBinding::Load {
    std::shared_ptr<const world::WorldAssets> assets;
    uint64_t content=0;
    std::shared_future<SurfaceAssets> ready;
};

void WorldSurfaceBinding::waitForPrewarm() const {
    if(!load_)return;
    const auto& assets=load_->ready.get();
    if(!assets.error.empty())throw std::runtime_error(assets.error);
}
void WorldSurfaceBinding::apply(NativeEarthViewFrame& frame,const NativeEarthViewRequest& request) {
    const auto& snapshot=*request.snapshot;
    const auto& assets=snapshot.visualAssets;
    if(!assets||request.section||(request.imagery&&request.waterAppearance)) {
        if(!assets){load_.reset();camera_.reset();}
        return;
    }
    const auto matches=[&](const auto& load){
        return load&&load->assets==assets&&load->content==snapshot.contentRevision;
    };
    if(!matches(load_)) {
        camera_.reset();
        error_.clear();
        // Only the index is shared, never the camera's mutable selection.
        static std::mutex guard;
        static std::vector<std::weak_ptr<Load>> active;
        std::lock_guard lock(guard);
        std::erase_if(active,[](const auto& item){return item.expired();});
        load_.reset();
        for(const auto& item:active)if(auto candidate=item.lock();matches(candidate)) {
            load_=std::move(candidate);
            break;
        }
        if(!load_) {
            using Pool=render::VoxelTaskScheduler;
            auto pending=Pool::shared().trySubmit(Pool::Kind::Terrain,
                [assets,seed=frame.scene]{return openSurfaces(assets->manifest,seed);});
            if(!pending.valid()){frame.pendingTiles=true;return;}
            load_=std::make_shared<Load>(Load{assets,snapshot.contentRevision,pending.share()});
            active.push_back(load_);
        }
    }
    if(load_->ready.wait_for(std::chrono::seconds(0))!=std::future_status::ready) {
        frame.pendingTiles=true;
        return;
    }
    if(error_.empty())try {
        const auto& result=load_->ready.get();
        if(!request.waterAppearance) {
            frame.view.waterAppearance=result.water;
            frame.view.estimatedShoreFloorCutoffM=result.shoreFloor;
        }
        if(!request.imagery&&result.imagery) {
            if(!camera_)camera_=result.imagery->createView();
            frame.imagery=camera_->apply(frame.scene,frame.view,request.camera.width,request.camera.height,
                                         true,request.imageryBudgetBytes);
        }
        if(!result.error.empty())frame.terrainError=result.error;
    } catch(const std::exception& e) {error_=e.what();}
    if(!error_.empty())frame.terrainError=error_;
}
}
