#include "State.h"
#include <vsgraysim/engine/ViewService.h>
#include "../gpu/DisplayQueue.h"
#include "../cpu/ViewPreparation.h"
#include <deque>
#include <vsgraysim/render/NativeEarth.h>
#include <numbers>

namespace vsgraysim::sdk {
struct Viewport::State {
    Camera camera;
    std::unique_ptr<earth::NativeEarthViewSession> session=std::make_unique<earth::NativeEarthViewSession>();
    engine::DisplayQueue queue;
    struct Pending {
        Version version;
        earth::NativeEarthCamera camera;
        engine::Snapshot source;
        world::ReadFrame business;
        earth::NativeEarthViewFrame prepared;
    };
    std::deque<Pending> pending;
    world::ReadFrame business;
    bool globe=false,configured=false;
    std::weak_ptr<engine::ViewCache> bound;
    Version version{};
    std::uint64_t serial=0;
    earth::NativeEarthCamera displayed;
    engine::Snapshot source;
    std::optional<earth::NativeEarthViewFrame> last;
};
Viewport::Viewport():state_(std::make_unique<State>()){}
Viewport::~Viewport()=default;
void Viewport::configure(const std::string& catalog,std::string_view env) {
    const auto j=engine::Json::parse(env);
    const auto empty=engine::Json::object();
    if(!state_->pending.empty())throw std::logic_error("drain the viewport before reconfiguration");
    auto session=std::make_unique<earth::NativeEarthViewSession>();
    session->configure(catalog,j.value("sky",empty),j.value("clouds",empty),j.value("ocean",empty));
    state_->session=std::move(session);
    state_->globe=!catalog.empty();
    state_->configured=true;
    state_->bound.reset();
    state_->last.reset();
    state_->business.reset();
    state_->source.reset();
}
void Viewport::setCamera(const Camera& c) {
    glm::dvec3 d,u;
    for(int i=0;i<3;++i) {
        d[i]=c.target[i]-c.eye[i];
        u[i]=c.up[i];
    }
    const double cross=glm::length(glm::cross(d,u));
    if(!c.width||!c.height||c.width>16384||c.height>16384||!std::isfinite(cross)||cross<1e-10||
       !(c.verticalFovDegrees>0&&c.verticalFovDegrees<179&&c.nearM>0&&c.nearM<c.farM&&
         std::isfinite(c.farM)&&c.exposure>0&&std::isfinite(c.exposure)))
        throw std::invalid_argument("invalid viewport camera");
    state_->camera=c;
}
bool Viewport::submit(const World& world) {
    auto& s=*state_;
    const auto& c=s.camera;
    earth::NativeEarthViewRequest request;
    if(!s.queue.accepts(c.width,c.height))return false;
    auto publication=world.state_->current();
    request.snapshot=publication?publication->frame->scene:world.state_->read();
    auto& cache=world.state_->views->cache;
    if(!cache)cache=std::make_shared<engine::ViewCache>();
    if(s.bound.lock()!=cache) {
        if(!s.pending.empty())return false;
        if(!s.configured) {
            const auto& defaults=world.state_->views->environment;
            auto session=std::make_unique<earth::NativeEarthViewSession>();
            if(defaults)session->configure(defaults->catalog,defaults->sky,defaults->clouds,defaults->ocean);
            s.globe=defaults&&!defaults->catalog.empty();
            s.session=std::move(session);
        }
        s.queue.resetHistory();
        s.bound=cache;
    }
    request.includeGlobalContext=s.globe;
    auto layers=world.landscape();
    if(layers.hasProfile())request.natureOverride=layers.profile();
    auto& camera=request.camera;
    camera.width=c.width;
    camera.height=c.height;
    camera.verticalFovRadians=float(c.verticalFovDegrees*std::numbers::pi/180.);
    camera.nearM=c.nearM;
    camera.farM=c.farM;
    camera.eye=c.eye;
    camera.target=c.target;
    camera.up=c.up;
    engine::prepareCamera(request,*cache,c.earthFixed);
    auto prepared=s.session->prepare(request);
    if(!prepared.drawable)throw std::runtime_error("world has no drawable frame");
    prepared.view.exposure=c.exposure;
    prepared.view.waterZones=layers.waterZones();
    // Merge into this immutable tick's presentation copy. Authoritative
    // vessel wakes always take precedence if the producer filled the atlas.
    if(auto& ocean=prepared.scene.ocean; ocean) {
        for(const auto& event:world.state_->impacts) {
            const double age=prepared.scene.timeSeconds-event.wave.birthSeconds;
            if(age<0)continue;
            if(age<event.wave.lifetimeSeconds&&ocean->wakes.size()<render::NativeSceneOcean::maximumWakes)
                ocean->wakes.push_back(event.wave);
            if(age<event.bubbles.lifetimeSeconds&&ocean->foam.size()<render::NativeSceneOcean::maximumFoam)
                ocean->foam.push_back(event.bubbles);
        }
    }
    const auto& snapshot=*request.snapshot;
    const Version version{snapshot.tick,snapshot.revision,snapshot.contentRevision,layers.revision(),snapshot.timeSeconds()};
    s.pending.push_back({version,camera,request.snapshot,std::move(publication),std::move(prepared)});
    const auto& submitted=s.pending.back().prepared;
    try {s.queue.submit(submitted.scene,submitted.view,c.width,c.height);}
    catch(...) {s.pending.pop_back();throw;}
    return true;
}
std::optional<Frame> Viewport::collect(bool wait) {
    auto& s=*state_;
    auto pixels=s.queue.collect(wait);
    if(!pixels)return {};
    auto item=std::move(s.pending.front());
    s.pending.pop_front();
    const auto& c=item.camera;
    if(pixels->size()!=size_t(c.width)*c.height*4)throw std::runtime_error("incomplete display readback");
    Frame out{item.version,++s.serial,c.width,c.height,item.prepared.pendingTiles,
              std::move(item.prepared.terrainError),std::move(*pixels)};
    s.version=item.version;
    s.source=std::move(item.source);
    s.business=std::move(item.business);
    s.displayed=c;
    s.last=std::move(item.prepared);
    return out;
}
std::optional<Frame> Viewport::poll(){return collect(false);}
Frame Viewport::render(const World& world) {
    if(!state_->pending.empty())throw std::logic_error("collect queued frames before synchronous render");
    submit(world);
    return collect(true).value();
}
std::optional<BusinessFrame> Viewport::business(std::uint64_t serial) const {
    if(!state_->last||serial!=state_->serial||!state_->business)return {};
    return describeBusiness(state_->business,state_->version);
}
engine::PickResult Viewport::pick(std::uint64_t serial,engine::ViewPoint point) const {
    if(!state_->last||state_->serial!=serial)return {};
    return engine::pickFrame(*state_->last,state_->displayed,*state_->source,point);
}
}
