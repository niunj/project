#include <vsgraysim/earth/VoxelUsdEdits.h>
#include <vsgraysim/engine/World.h>
#include <vsgraysim/earth/EarthSurface.h>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace vsgraysim::engine {
namespace {
class World final : public IWorldSession {
    std::unique_ptr<earth::VoxelScene> local;
    std::optional<earth::VoxelScene::Preparation> pending;
    std::string pendingPath;
    Snapshot remote;
    bool following=false;
    double target=0;
    earth::VoxelScene& writable() const {
        if(!local||following)throw std::logic_error("No local editable world");
        return *local;
    }
    void install(std::unique_ptr<earth::VoxelScene> next,bool paused) {
        next->setPaused(paused);
        target=next->snapshot()->timeSeconds();
        local=std::move(next);
        remote.reset();
        following=false;
    }
public:
    Snapshot snapshot() const override {return local?local->snapshot():remote;}
    earth::VoxelScene* localScene() const override {return local.get();}
    bool open(const Json& settings) override {
        pending.reset();
        if(!settings.contains("checkpoint")&&settings.value("background_loading",false)){
            pendingPath=settings.at("scene_json").get<std::string>();
            pending.emplace(earth::VoxelScene::prepareFileAsync(pendingPath));
            return false;
        }
        install(settings.contains("checkpoint")?earth::VoxelScene::load(settings.at("checkpoint"),settings.value("source_path",std::string{})):
            earth::VoxelScene::open(settings.at("scene_json").get<std::string>()),settings.value("paused",true));
        return true;
    }
    bool loading() const override {return pending.has_value();}
    bool poll(bool paused) override {
        if(!pending||pending->document.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return false;
        auto prepared=std::move(*pending);
        pending.reset();
        install(earth::VoxelScene::load(prepared.document.get(),pendingPath),paused);
        return true;
    }
    void follow() override {
        pending.reset();
        local.reset();
        following=true;
    }
    bool bind(Snapshot next) override {
        if(!following||!next||pending)throw std::logic_error("Expected an external voxel publication");
        const bool first=!remote;
        remote=std::move(next);
        return first;
    }
    bool paused() const override {return !local||local->paused();}
    void setPaused(bool value) override {writable().setPaused(value);}
    void advancePreview(double seconds) override {
        if(paused())return;
        if(!std::isfinite(seconds)||seconds<0)throw std::invalid_argument("Invalid preview time increment");
        const auto next=std::max(target,local->snapshot()->timeSeconds())+seconds;
        local->advanceTo(next);
        target=next;
    }
    void edit(const Json& commands,uint64_t expected,Snapshot prepared) override {
        writable().edit(commands,expected,std::move(prepared));
    }
    void restoreAuthored(Snapshot before,uint64_t expected) override {
        writable().restoreAuthored(std::move(before),expected);
    }
    void importPrepared(Snapshot candidate,uint64_t expected) override {
        writable().importPrepared(std::move(candidate),expected);
    }
    void applyUsd(const std::string& path) override {earth::applyVoxelUsdEdits(path,writable());}
    void saveUsd(const std::string& path) const override {earth::saveVoxelUsdEdits(path,*writable().snapshot());}
    Json checkpoint() const override {return writable().checkpoint();}
};
class Assets final : public IAssetService {
public:
    earth::VoxelScene::ImportPreparation prepare(const Json& doc) const override {
        return earth::VoxelScene::prepareImportAsync(doc);
    }
    earth::VoxelSceneObject model(const std::string& id,const std::filesystem::path& path,
        const simcore::geo::GeoAnchor& anchor,uint32_t dimension) const override {
        Json doc={{"format","voxel-scene-v1"},{"coordinates","east-up-south-metres"},{"fixed_step_seconds",.02},
            {"geo_anchor",{{"lat",anchor.lat_deg},{"lon",anchor.lon_deg},{"alt",anchor.alt_m},{"heading_deg",anchor.heading_deg}}},
            {"objects",Json::array({{{"id",id},{"role","target"},{"position_m",{0.,0.,0.}},
                {"source",{{"type","mesh"},{"path",std::filesystem::absolute(path).string()},
                           {"max_dimension",dimension},{"surface_detail","source_clipped"}}}}})}};
        return earth::VoxelScene::load(doc)->snapshot()->objects.at(id);
    }
};
}
std::unique_ptr<IWorldSession> createWorld(){return std::make_unique<World>();}
const IAssetService& assets(){static const Assets instance;return instance;}

std::optional<earth::VoxelSceneHit> IWorldReader::raycast(const earth::VoxelSceneSnapshot& state,
    glm::dvec3 origin,glm::dvec3 direction,double range,bool terrainOnly,bool preview) {
    if(!preview)return earth::raycastVoxelScene(state,origin,direction,range,terrainOnly);
    std::optional<earth::VoxelSceneHit> hit;
    for(const auto& [id,obj]:state.objects){
        if(terrainOnly&&obj.role!="terrain")continue;
        const auto inverse=glm::inverse(obj.basePose);
        glm::dvec3 local,normal;
        if(!obj.surface().intersectLocal(glm::dvec3(inverse*glm::dvec4(origin,1.)),glm::dmat3(inverse)*direction,range,local,normal))continue;
        auto world=glm::dvec3(obj.basePose*glm::dvec4(local,1.));
        auto distance=glm::length(world-origin);
        if(!hit||distance<hit->distance)hit=earth::VoxelSceneHit{id,distance,world,normal};
    }
    return hit;
}
void commitLandscape(IWorldEditor& editor,const LandscapePlan& plan){
    if(!plan.base||plan.base!=editor.snapshot())throw std::logic_error("Landscape preview is stale");
    if(!editor.paused())throw std::logic_error("Pause before committing landscape edits");
    editor.edit(plan.commands,plan.base->revision,plan.prepared);
}
}
