#include "State.h"
#include <vsgraysim/earth/EarthDataService.h>
#ifdef VOXEL_SDK_GIS_DIR
#include <dlfcn.h>
#include <filesystem>
#include <cstdlib>
#endif
#include <vsgraysim/earth/VoxelOcean.h>
#include <vsgraysim/world/WorldAssets.h>
#include <cmath>
#include <algorithm>
namespace vsgraysim::sdk {
using engine::Json;
void configureSurveyData() {
    static const bool configured=[] {
        Json options=Json::object();
#ifdef VOXEL_SDK_GIS_DIR
        Dl_info module{};
        if(dladdr(reinterpret_cast<const void*>(&configureSurveyData),&module)&&module.dli_fname) {
            namespace fs=std::filesystem;
            const auto data=(fs::absolute(module.dli_fname).parent_path()/VOXEL_SDK_GIS_DIR).lexically_normal();
            if(fs::is_regular_file(data/"proj"/"proj.db"))options["proj_data"]=(data/"proj").string();
            if(fs::is_directory(data/"gdal"))options["gdal_data"]=(data/"gdal").string();
        }
        // Honour hosts that configure only the older PROJ_LIB name.
        if(!std::getenv("PROJ_DATA"))
            if(const auto* path=std::getenv("PROJ_LIB"))options["proj_data"]=path;
#endif
        earth::EarthDataService::configureLocalSources(options);
        return true;
    }();
    (void)configured;
}
World::World():state_(std::make_unique<State>()){configureSurveyData();}
World::World(std::unique_ptr<State> s):state_(std::move(s)){}
World::~World()=default;
World World::pin() const {
    auto p=state_->current();
    if(!p)throw std::logic_error("pin requires a bound simulation");
    auto next=std::make_unique<State>();
    next->pinned=std::move(p);
    next->views=state_->views;
    next->impacts=state_->impacts;
    return World(std::move(next));
}
std::optional<BusinessFrame> World::business() const {
    const auto p=state_->current();
    if(!p)return {};
    const auto& s=*p->frame->scene;
    return describeBusiness(p,{s.tick,s.revision,s.contentRevision,landscape().revision(),s.timeSeconds()});
}
BusinessFrame describeBusiness(const world::ReadFrame& p,Version version) {
    return BusinessFrame{version,p->serial,
                         p->frame->platforms.dump(),p->frame->presentation.dump(),p->equipment.dump()};
}
void World::open(const std::string& file) {
    auto next=std::make_unique<State>();
    next->session->open({{"scene_json",file}});
    state_.swap(next);
}
void World::load(std::string_view checkpoint,const std::string& path) {
    auto next=std::make_unique<State>();
    auto data=Json::parse(checkpoint);
    if(data.value("format","")=="voxel-engine-world-v1") {
        next->layers.load(next->layers.snapshot(),data.at("landscape").dump());
        auto scene=std::move(data.at("checkpoint"));
        if(data.contains("world_assets"))scene["world_assets"]=data.at("world_assets");
        data=std::move(scene);
    }
    next->session->open({{"checkpoint",std::move(data)},{"source_path",path}});
    state_.swap(next);
}
std::string World::save() const {
    state_->requireLocal();
    Json out={{"format","voxel-engine-world-v1"},{"checkpoint",state_->session->checkpoint()},
              {"landscape",Json::parse(landscape().encode())}};
    if(auto assets=state_->read()->visualAssets)out["world_assets"]=assets->manifest.string();
    return out.dump();
}
Version World::version() const {
    auto s=state_->read();
    return {s->tick,s->revision,s->contentRevision,landscape().revision(),s->timeSeconds()};
}
bool World::paused() const {return state_->stream?state_->stream->paused():state_->session->paused();}
void World::pause(bool p){state_->requireLocal();state_->session->setPaused(p);}
void World::advance(double dt){state_->requireLocal();state_->session->advancePreview(dt);}
void World::edit(std::string_view commands,std::uint64_t revision) {
    state_->writable(revision);
    state_->session->edit(Json::parse(commands),revision);
}
std::optional<Hit> World::raycast(Vector o,Vector d,double range,bool groundOnly) const {
    const double norm=std::hypot(d[0],d[1],d[2]);
    if(!std::isfinite(norm)||norm==0||!std::isfinite(range)||range<=0||
       !std::isfinite(o[0])||!std::isfinite(o[1])||!std::isfinite(o[2]))throw std::invalid_argument("invalid world ray");
    auto h=engine::IWorldReader::raycast(*state_->read(),{o[0],o[1],o[2]},
                                         {d[0]/norm,d[1]/norm,d[2]/norm},range,groundOnly);
    if(!h)return {};
    return Hit{h->object,h->distance,{h->position.x,h->position.y,h->position.z},{h->normal.x,h->normal.y,h->normal.z}};
}
bool World::emitWaterImpact(water::XZ center,float radius,float speed,std::uint32_t seed) {
    const auto snapshot=state_->read();
    const auto now=snapshot->timeSeconds();
    auto profile=landscape().profile().water;
    if(const auto local=landscape().sample({center[0],center[1]}).water)profile=local->optics;
    const auto splash=water::impact(profile,center,now,radius,speed,seed);
    if(!snapshot->ocean)return false;
    const auto& surface=*snapshot->ocean;
    if(std::max(std::abs(center[0]),std::abs(center[1]))>surface.halfExtent)return false;
    auto& active=state_->impacts;
    std::erase_if(active,[&](const auto& event) {
        const double age=now-event.wave.birthSeconds;
        return age<0||age>=std::max(event.wave.lifetimeSeconds,event.bubbles.lifetimeSeconds);
    });
    if(active.size()+surface.wakes.size()>=earth::VoxelOcean::maximumWakes||
       active.size()+surface.foam.size()>=earth::VoxelOcean::maximumFoam)return false;
    active.push_back(splash);
    return true;
}
nature::Snapshot World::landscape() const {return state_->layers.snapshot();}
nature::Snapshot World::preview(const nature::Snapshot& s,const nature::Edits& e) const {
    return state_->layers.preview(s,e);
}
void World::commit(const nature::Snapshot& p,std::uint64_t revision) {
    state_->writable(revision);
    state_->layers.commit(p);
}
void World::undo(const nature::Snapshot& s,std::uint64_t revision) {
    state_->writable(revision);
    state_->layers.undo(s);
}
}
