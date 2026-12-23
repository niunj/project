#include <vsgraysim/engine/OffscreenQueue.h>
#include <algorithm>
#include <vsgraysim/task_runtime/TaskExecutor.h>
#include <stdexcept>

namespace vsgraysim::engine {
void OffscreenQueue::warmup() {
    if(renderer_||starting_.valid())return;
    // Keep device creation off the render worker pool. Pipeline creation may
    // itself join jobs on that pool. No scene or Qt object crosses threads.
    try {
        starting_=std::async(std::launch::async,[extent=extent_] {
            return std::make_unique<render::NativeVoxelRenderer>(extent,render::NativeVoxelRenderer::DisplayWorker{});
        });
    } catch(const std::system_error&) {} // ensureRenderer can initialize inline.
}
void OffscreenQueue::ensureRenderer() {
    if(!renderer_)renderer_=starting_.valid()?starting_.get():
        std::make_unique<render::NativeVoxelRenderer>(extent_,render::NativeVoxelRenderer::DisplayWorker{});
}

earth::NativeEarthViewFrame OffscreenQueue::prepare(IViewService& session,earth::NativeEarthViewRequest request){
    std::lock_guard lock(publicationMutex_);
    // A cut can require a different set of solids. Never replace the common
    // publication just because a single operator opened the section tool.
    request.publication=request.section?nullptr:&publication_;
    if(!request.section) {
        request.terrainGroup=terrain_;
        request.sharedTerrain=&preparedTerrain_;
    }
    return session.prepare(request);
}

struct OffscreenQueue::PreparationLane {
    tasks::TaskExecutor<1> worker{{1,{1},{0}}};
};

std::future<earth::NativeEarthViewFrame> OffscreenQueue::prepareAsync(
        IViewService& service,earth::NativeEarthViewRequest request) {
    if(!request.snapshot||request.imagery||request.publication||request.sharedTerrain||request.terrainGroup)
        throw std::invalid_argument("async preparation requires an owned snapshot without external bindings");
    if(!preparation_)preparation_=std::make_shared<PreparationLane>();
    std::packaged_task<earth::NativeEarthViewFrame()> task(
        [this,&service,request=std::move(request)]() mutable {return prepare(service,std::move(request));});
    auto result=task.get_future();
    preparation_->worker.submit(0,[run=std::move(task),wake=wake_]() mutable {
        run(); // publish the future, including any exception, before waking the owner
        if(wake)wake();
    });
    return result;
}

std::shared_ptr<render::ExternalDisplayBuffer> OffscreenQueue::createExternalDisplay(){
    ensureRenderer();
    return renderer_->createExternalDisplay();
}

void OffscreenQueue::submit(uint64_t slot,earth::NativeEarthViewFrame&& frame,bool cut,Delivery deliver,
                            std::shared_ptr<render::ExternalDisplayBuffer> surface){
    flush();
    launch({{slot,std::move(frame),std::move(deliver),{}},cut,std::move(surface),{},{}});
}

void OffscreenQueue::stage(uint64_t slot,earth::NativeEarthViewFrame&& frame,bool cut,Delivery deliver,
                           std::shared_ptr<render::ExternalDisplayBuffer> surface,
                           earth::NativeEarthViewRequest request,std::function<void()> arm){
    if(bool(surface)!=bool(arm)||!request.snapshot||request.section||request.globeOnly||!frame.drawable||!deliver||busy(slot))
        throw std::invalid_argument("invalid mirrored view candidate");
    flush();
    request.publication=nullptr;
    staged_=Candidate{{slot,std::move(frame),std::move(deliver),{}},cut,std::move(surface),std::move(request),std::move(arm)};
}

bool OffscreenQueue::join(uint64_t slot,const earth::NativeEarthViewRequest& b,const Delivery& deliver,
                          const std::shared_ptr<render::ExternalDisplayBuffer>& surface,std::function<void()> arm){
    if(!staged_||!deliver||busy(slot)||bool(surface)!=bool(arm)||
       bool(staged_->surface)!=bool(surface)||(surface&&staged_->surface==surface))return false;
    const auto& a=staged_->request;
    // One immutable publication, one authoritative tile demand and one
    // temporal history. The snapshot supplies the anchor and simulation time.
    if(a.snapshot!=b.snapshot||b.section||b.globeOnly||a.camera!=b.camera||
       a.navigating!=b.navigating||a.overlays!=b.overlays||a.voxelColumns!=b.voxelColumns||
       a.natureOverride!=b.natureOverride||a.waterAppearance!=b.waterAppearance||
       a.imagery!=b.imagery||a.imageryBudgetBytes!=b.imageryBudgetBytes||
       a.includeGlobalContext!=b.includeGlobalContext||a.simulationSeconds!=b.simulationSeconds)return false;
    auto first=std::move(*staged_);
    staged_.reset();
    launch(std::move(first),Candidate{{slot,{},deliver,{}},false,surface,{},std::move(arm)});
    return true;
}

void OffscreenQueue::flush(){
    if(!staged_)return;
    auto job=std::move(*staged_);
    staged_.reset();
    launch(std::move(job));
}

void OffscreenQueue::launch(Candidate job,std::optional<Candidate> peer){
    const auto slot=job.input.slot;
    if(!job.input.frame.drawable||!job.input.deliver)throw std::invalid_argument("invalid offscreen submission");
    ensureRenderer();
    // A follower has no history for the skipped camera positions. Reset it
    // only on divergence, without disturbing the other camera's history.
    const bool cut=job.cut||mirrored_.contains(slot);
    if(cut||full()||busy(slot))drain();
    const auto& frame=job.input.frame;
    const bool moving=frame.navigating;
    if(!renderer_->trySetInteraction(frame.view,moving)){
        drain();
        if(!renderer_->trySetInteraction(frame.view,moving))throw std::logic_error("offscreen resize still busy");
    }
    renderer_->selectView(slot);
    if(cut)renderer_->resetHistory();
    mirrored_.erase(slot);
    if(peer){
        job.input.peer=peer->input.slot;
        auto send=std::move(job.input.deliver);
        job.input.deliver=[send=std::move(send),other=std::move(peer->input.deliver),surface=peer->surface]
            (earth::NativeEarthViewFrame& frame,render::NativeVoxelFrame&& result){
            // Retain the mapped buffer through both synchronous mailbox copies.
            // The two sessions still own independent hit tests and encoders.
            result.sharedSceneOutput=true;
            auto replica=frame;
            auto stats=result;
            stats.externalDisplay=surface;
            send(frame,std::move(result));
            other(replica,std::move(stats));
        };
    }
    pending_.push_back(std::move(job.input));
    const auto& input=pending_.back().frame;
    try {
        if(job.surface)renderer_->enqueueExternal(input.scene,input.view,job.surface,peer?peer->surface:nullptr);
        else renderer_->enqueue(input.scene,input.view,render::NativeVoxelReadback::MappedDisplay);
    }catch(...){
        pending_.pop_back();
        throw;
    }
    if(peer)mirrored_.insert(peer->input.slot);
    if(job.arm)job.arm();
    if(peer&&peer->arm)peer->arm();
    if(wake_)renderer_->notifyOnCompletion(wake_);
}
bool OffscreenQueue::busy(uint64_t slot) const {
    return (staged_&&staged_->input.slot==slot)||
        std::any_of(pending_.begin(),pending_.end(),[slot](const auto& p){return p.slot==slot||p.peer==slot;});
}
void OffscreenQueue::deliver(render::NativeVoxelFrame result){
    auto entry=std::move(pending_.front());
    pending_.pop_front();
    entry.deliver(entry.frame,std::move(result));
}
void OffscreenQueue::retireReady(){
    while(!empty()){
        auto ready=renderer_->tryCollect();
        if(!ready)break;
        deliver(std::move(*ready));
    }
}
void OffscreenQueue::drain(){
    flush();
    while(!empty())deliver(renderer_->collect());
}
void OffscreenQueue::release(uint64_t slot){
    drain();
    mirrored_.erase(slot);
    if(renderer_)renderer_->releaseView(slot);
}
}
