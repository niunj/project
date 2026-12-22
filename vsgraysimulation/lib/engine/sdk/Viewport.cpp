#include "State.h"
#include <vsgraysim/engine/ViewService.h>
#include "../gpu/DisplayQueue.h"
#include "../cpu/ViewPreparation.h"
#include <deque>
#include <utility>
#include <chrono>
#include <vsgraysim/task_runtime/TaskExecutor.h>
#include <cmath>
#include <vsgraysim/render/NativeEarth.h>
#include <numbers>

namespace vsgraysim::sdk {
struct Viewport::State {
    Camera camera;
    float budgetMs=0;
    unsigned flightLimit=2;
    ResourcePriority priority=ResourcePriority::Normal;
    ResourcePlanFrame plan;
    AdaptiveQualityFrame quality;
    ShadingFrame shading;
    std::unique_ptr<earth::NativeEarthViewSession> session=std::make_unique<earth::NativeEarthViewSession>();
    engine::DisplayQueue queue;
    ComputedFrame products;
    ResidencyFrame residency;
    SharedPageFrame shared;
    DynamicPageFrame dynamic;
    engine::DisplayQueue::Selection selection;
    struct Pending {
        Version version;
        earth::NativeEarthCamera camera;
        engine::Snapshot source;
        world::ReadFrame business;
        std::shared_ptr<const earth::NativeEarthViewFrame> prepared;
        engine::DisplayQueue::Selection selection{};
    };
    struct Ticket {
        earth::NativeEarthCamera camera;
        std::future<Pending> submitted;
        std::optional<Pending> ready;
    };
    std::deque<Ticket> pending;
    world::ReadFrame business;
    bool globe=false,configured=false;
    std::weak_ptr<engine::ViewCache> bound;
    Version version{};
    std::uint64_t serial=0;
    earth::NativeEarthCamera displayed;
    engine::Snapshot source;
    std::shared_ptr<const earth::NativeEarthViewFrame> last;
    struct StreamIdentity {};
    std::shared_ptr<const StreamIdentity> identity=std::make_shared<StreamIdentity>();
    std::weak_ptr<const StreamIdentity> replaySource;
    std::mutex display;
    // With two FIFO tickets at most one older image can be ready when
    // recording starts. Move it and all of its telemetry out of the Vulkan
    // critical section before submitting a potentially expensive new view.
    struct Completion {
        ComputedFrame products;
        ResidencyFrame residency;
        SharedPageFrame shared;
        DynamicPageFrame dynamic;
        ResourcePlanFrame plan;
        AdaptiveQualityFrame quality;
        ShadingFrame shading;
        std::optional<std::vector<std::uint8_t>> pixels;

        bool read(engine::DisplayQueue& queue,bool wait) {
            pixels=queue.collect(wait,&products,&residency,&shared,&dynamic,&plan,&quality,&shading);
            return pixels.has_value();
        }
    };
    std::mutex mailbox;
    std::optional<Completion> completed;

    std::optional<Completion> takeCompleted() {
        std::lock_guard lock(mailbox);
        return std::exchange(completed,std::nullopt);
    }
    std::optional<Completion> receive(bool wait) {
        if(auto ready=takeCompleted())return ready;
        std::unique_lock lock(display,std::defer_lock);
        if(wait)lock.lock();
        else if(!lock.try_lock())return {};
        // The producer may have transferred the old image between locks.
        if(auto ready=takeCompleted())return ready;
        Completion next;
        if(!next.read(queue,wait))return {};
        return next;
    }
    // Both lanes are FIFO. Preparation of N+1 may run while N is recording.
    // Destroy the executor first, before releasing the session and the queue.
    using Lanes=tasks::TaskExecutor<2>;
    std::optional<Lanes> lanes;
    using Prepared=std::shared_ptr<const earth::NativeEarthViewFrame>;
    template<class F> void enqueue(Pending item,F prepare) {
        if(!lanes)lanes.emplace(Lanes::Policy{2,{1,1},{0,1},4});
        const bool hasPrevious=!pending.empty();
        pending.push_back({item.camera,{},{}});
        std::shared_future<Prepared> result;
        try {
            result=lanes->submit(0,std::move(prepare)).share();
            pending.back().submitted=lanes->submit(1,[this,item=std::move(item),result,
                    priority=priority,budgetMs=budgetMs,hasPrevious]() mutable {
                item.prepared=result.get();
                const auto& original=item.prepared->view;
                std::unique_lock lock(display);
                const auto deliver=[this] {
                    Completion previous;
                    if(previous.read(queue,false)) {
                        std::lock_guard publish(mailbox);
                        completed.emplace(std::move(previous));
                    }
                };
                if(hasPrevious)deliver();
                if(original.resourcePriority==uint8_t(priority)&&original.frameBudgetMs==budgetMs)
                    queue.submit(item.prepared->scene,original,item.camera.width,item.camera.height,deliver,&item.selection);
                else {
                    auto view=original;
                    view.resourcePriority=uint8_t(priority);
                    view.frameBudgetMs=budgetMs;
                    queue.submit(item.prepared->scene,view,item.camera.width,item.camera.height,deliver,&item.selection);
                }
                return std::move(item);
            });
        }catch(...) {
            // A failed second enqueue must not leave a borrowed session
            // behind when the caller reconfigures the viewport.
            if(result.valid())result.wait();
            pending.pop_back();
            throw;
        }
    }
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
    state_->replaySource.reset();
    state_->identity=std::make_shared<State::StreamIdentity>();
    state_->last.reset();
    state_->selection.reset();
    state_->business.reset();
    state_->source.reset();
}
void Viewport::setFrameBudgetMs(float ms){
    if(!std::isfinite(ms)||ms<0)throw std::invalid_argument("invalid viewport frame budget");
    state_->budgetMs=ms;
}
std::optional<ShadingFrame> Viewport::shading(std::uint64_t serial)const{
    if(!state_->last||serial!=state_->serial)return {};
    return state_->shading;
}
std::optional<AdaptiveQualityFrame> Viewport::adaptiveQuality(std::uint64_t serial)const{
    if(!state_->last||serial!=state_->serial)return {};
    return state_->quality;
}
void Viewport::setResourcePriority(ResourcePriority priority){
    if(priority>ResourcePriority::Independent)throw std::invalid_argument("invalid resource priority");
    state_->priority=priority;
}
std::optional<ResourcePlanFrame> Viewport::resourcePlan(std::uint64_t serial)const{
    if(!state_->last||serial!=state_->serial)return {};
    return state_->plan;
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
void Viewport::connectProducts(int socket,bool publisher) {
    auto& s=*state_;
    if(!s.pending.empty())throw std::logic_error("drain the viewport before changing the product channel");
    s.queue.connectProducts(socket,publisher);
}
void Viewport::waitForSurfacePrewarm() const {
    for(auto& ticket:state_->pending)if(ticket.submitted.valid())ticket.submitted.wait();
    state_->session->waitForSurfacePrewarm();
}
void Viewport::setRenderScale(float scale) {
    if(!state_->pending.empty())throw std::logic_error("drain frames before changing render scale");
    state_->queue.setRenderScale(scale);
}
void Viewport::prewarmDevice() {
    auto& s=*state_;
    if(s.pending.empty())s.queue.prewarm(s.camera.width,s.camera.height);
}
void Viewport::prepareDevice() {
    auto& s=*state_;
    if(!s.pending.empty())throw std::logic_error("drain the viewport before preparing the device");
    s.queue.prepare(s.camera.width,s.camera.height);
}
void Viewport::setMaxFramesInFlight(unsigned count) {
    if(count!=1&&count!=2)throw std::invalid_argument("viewport requires one or two slots");
    if(!state_->pending.empty())throw std::logic_error("drain frames before changing the submission limit");
    state_->flightLimit=count;
}
bool Viewport::submit(const World& world) {
    auto& s=*state_;
    const auto& c=s.camera;
    earth::NativeEarthViewRequest request;
    if(s.pending.size()>=s.flightLimit)return false;
    if(!s.pending.empty()&&(s.pending.front().camera.width!=c.width||s.pending.front().camera.height!=c.height))return false;
    prewarmDevice();
    auto publication=world.state_->current();
    request.snapshot=publication?publication->frame->scene:world.state_->read();
    auto& views=*world.state_->views;
    std::call_once(views.initializeCache,[&]{views.cache=std::make_shared<engine::ViewCache>();});
    const auto& cache=views.cache;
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
        s.replaySource.reset();
        s.identity=std::make_shared<State::StreamIdentity>();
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
    const auto& snapshot=*request.snapshot;
    const Version version{snapshot.tick,snapshot.revision,snapshot.contentRevision,layers.revision(),snapshot.timeSeconds()};
    State::Pending packet{version,camera,request.snapshot,std::move(publication),{}};
    s.enqueue(std::move(packet),[cache,session=s.session.get(),request=std::move(request),
                                exposure=c.exposure,zones=layers.waterZones(),impacts=world.state_->impacts]() mutable {
        auto prepared=[&]{
            std::lock_guard guard(cache->preparation);
            return session->prepare(request);
        }();
        if(!prepared.drawable)throw std::runtime_error("world has no drawable frame");
        prepared.view.exposure=exposure;
        prepared.view.waterZones=std::move(zones);
        // Merge into this immutable tick's presentation copy. Authoritative
        // vessel wakes always take precedence if the producer filled the atlas.
        if(auto& ocean=prepared.scene.ocean; ocean) {
            for(const auto& event:impacts) {
                const double age=prepared.scene.timeSeconds-event.wave.birthSeconds;
                if(age<0)continue;
                if(age<event.wave.lifetimeSeconds&&ocean->wakes.size()<render::NativeSceneOcean::maximumWakes)
                    ocean->wakes.push_back(event.wave);
                if(age<event.bubbles.lifetimeSeconds&&ocean->foam.size()<render::NativeSceneOcean::maximumFoam)
                    ocean->foam.push_back(event.bubbles);
            }
        }
        return std::make_shared<const earth::NativeEarthViewFrame>(std::move(prepared));
    });
    return true;
}
Frame Viewport::renderFrom(const Viewport& source,std::uint64_t serial) {
    auto& s=*state_;
    const auto& origin=*source.state_;
    if(this==&source||!origin.last||serial!=origin.serial)
        throw std::invalid_argument("expected a current frame from another viewport");
    if(!s.pending.empty())throw std::logic_error("collect queued frames before synchronous render");
    if(s.replaySource.lock()!=origin.identity){
        s.queue.resetHistory();
        s.bound.reset();
        s.replaySource=origin.identity;
        s.identity=std::make_shared<State::StreamIdentity>();
    }
    s.enqueue({origin.version,origin.displayed,origin.source,origin.business,{},origin.selection},[frame=origin.last]{return frame;});
    return collect(true).value();
}
std::optional<Frame> Viewport::collect(bool wait) {
    auto& s=*state_;
    if(s.pending.empty())return {};
    auto& ticket=s.pending.front();
    if(!ticket.ready) {
        if(!wait&&ticket.submitted.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return {};
        try {ticket.ready.emplace(ticket.submitted.get());}
        catch(...) {s.pending.pop_front();throw;}
    }
    auto delivery=s.receive(wait);
    if(!delivery)return {};
    auto& [products,residency,shared,dynamic,plan,quality,shading,pixels]=*delivery;
    auto item=std::move(*ticket.ready);
    s.pending.pop_front();
    const auto& c=item.camera;
    if(pixels->size()!=size_t(c.width)*c.height*4)throw std::runtime_error("incomplete display readback");
    Frame out{item.version,++s.serial,c.width,c.height,item.prepared->pendingTiles,
              item.prepared->terrainError,std::move(*pixels)};
    if(auto& imagery=item.prepared->imagery;imagery){
        products.mergedDecodes=imagery->mergedDecodes;
        products.predictedPages=imagery->predictedPages;
        products.predictedHits=imagery->predictedHits;
        products.predictedGpuHints=imagery->predictedGpuHints;
    }
    s.products=products;
    s.residency=residency;
    s.plan=plan;
    s.quality=quality;
    s.shading=shading;
    s.shared=shared;
    s.dynamic=dynamic;
    s.version=item.version;
    s.source=std::move(item.source);
    s.business=std::move(item.business);
    s.displayed=c;
    s.selection=std::move(item.selection);
    s.last=std::move(item.prepared);
    return out;
}
std::optional<ComputedFrame> Viewport::computedResources(std::uint64_t serial) const {
    if(!state_->last||serial!=state_->serial)return {};
    return state_->products;
}
std::optional<ResidencyFrame> Viewport::residency(std::uint64_t serial) const {
    if(!state_->last||serial!=state_->serial)return {};
    return state_->residency;
}
std::optional<DynamicPageFrame> Viewport::dynamicPages(std::uint64_t serial)const{
    if(!state_->last||serial!=state_->serial)return {};
    return state_->dynamic;
}
std::optional<SharedPageFrame> Viewport::sharedPages(std::uint64_t serial)const{
    if(!state_->last||serial!=state_->serial)return {};
    return state_->shared;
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
