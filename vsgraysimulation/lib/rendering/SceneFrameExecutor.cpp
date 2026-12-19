#include <vsgraysim/render/SceneFrameExecutor.h>
#include <vsg/all.h>
#include <algorithm>
#include <mutex>
#include <stdexcept>

namespace vsgraysim::render {
namespace {
struct PassContexts final : vsg::Visitor {
    vsg::CompileTraversal& compiler;
    vsg::ref_ptr<vsg::TransferTask> transfer;
    vsg::RenderGraph* pass=nullptr;
    explicit PassContexts(vsg::CompileTraversal& c,vsg::ref_ptr<vsg::TransferTask> t)
        :compiler(c),transfer(std::move(t)) {overrideMask=vsg::MASK_ALL;}
    void apply(vsg::Object& object) override {object.traverse(*this);}
    void apply(vsg::RenderGraph& graph) override {
        auto* previous=pass;
        pass=&graph;
        graph.traverse(*this);
        pass=previous;
    }
    void apply(vsg::View& view) override {
        if(!pass)return;
        if(pass->framebuffer)compiler.add(*pass->framebuffer,transfer,vsg::ref_ptr<vsg::View>(&view));
        else if(pass->window)compiler.add(*pass->window,transfer,vsg::ref_ptr<vsg::View>(&view));
    }
};

void prepareBins(const vsg::ResourceRequirements::Views& views) {
    for(const auto& [view,details]:views) {
        if(!view)continue;
        auto& bins=const_cast<vsg::View*>(view)->bins;
        for(auto id:details.indices) {
            if(std::any_of(bins.begin(),bins.end(),[id](const auto& b){return b->binNumber==id;}))continue;
            const auto order=id==0?vsg::Bin::NO_SORT:id<0?vsg::Bin::ASCENDING:vsg::Bin::DESCENDING;
            bins.emplace_back(vsg::Bin::create(id,order));
        }
    }
}
void finish(vsg::CompileTraversal& traversal) {
    if(traversal.record())traversal.waitForCompletion();
}
}
struct SceneCompiler::State {
    std::mutex mutex;
    vsg::ref_ptr<vsg::CompileTraversal> passes=vsg::CompileTraversal::create();
};
SceneCompiler::~SceneCompiler()=default;
SceneCompiler::SceneCompiler(vsg::RecordAndSubmitTask& task):state_(std::make_unique<State>()) {
    PassContexts discover(*state_->passes,task.transferTask);
    for(auto& graph:task.commandGraphs)graph->accept(discover);
    if(state_->passes->contexts.empty())state_->passes->add(task.device,task.transferTask);
}
vsg::CompileResult SceneCompiler::compile(vsg::ref_ptr<vsg::Object> object,ContextSelectionFunction select) {
    vsg::CompileResult result;
    try {
        if(!object)throw std::invalid_argument("missing scene resource");
        std::lock_guard lock(state_->mutex);
        vsg::CollectResourceRequirements collection;
        object->accept(collection);
        auto& request=collection.requirements;
        auto work=vsg::CompileTraversal::create();
        for(const auto& context:state_->passes->contexts) {
            if(select&&!select(*context))continue;
            auto status=context->reserve(request);
            if(status!=VK_SUCCESS)throw vsg::Exception{"scene resource reservation failed",status};
            work->contexts.push_back(context);
            if(auto view=context->view.ref_ptr())result.views[view.get()].add(request.viewDetailsStack.top());
        }
        if(work->contexts.empty())throw std::runtime_error("scene resource has no matching render pass");
        object->accept(*work);
        finish(*work);
        result.dynamicData=request.dynamicData;
        result.maxSlots=request.maxSlots;
        result.result=VK_SUCCESS;
    } catch(const vsg::Exception& e) {result.result=e.result;result.message=e.message;}
      catch(const std::exception& e) {result.result=VK_ERROR_UNKNOWN;result.message=e.what();}
    return result;
}
void SceneFrameExecutor::bind(vsg::CommandGraphs graphs) {
    if(graphs.empty()||!recordAndSubmitTasks.empty())throw std::logic_error("invalid scene output binding");
    const auto device=graphs.front()->device;
    const auto family=graphs.front()->queueFamily;
    for(auto& graph:graphs)if(graph->device!=device||graph->queueFamily!=family)
        throw std::invalid_argument("scene passes must share the output queue");
    auto task=vsg::RecordAndSubmitTask::create(device.get());
    task->queue=device->getQueue(family);
    task->transferTask->transferQueue=task->queue;
    task->commandGraphs=std::move(graphs);
    recordAndSubmitTasks.emplace_back(std::move(task));
}
vsg::CompileResult SceneFrameExecutor::compile() {
    auto& task=*recordAndSubmitTasks.at(0);
    vsg::CollectResourceRequirements collection;
    for(auto& graph:task.commandGraphs)graph->accept(collection);
    auto& request=collection.requirements;
    if(request.containsPagedLOD)throw std::logic_error("resolve paged models through the scene asset importer before drawing");
    prepareBins(request.views);
    task.transferTask->minimumStagingBufferSize=request.minimumStagingBufferSize;
    auto work=vsg::CompileTraversal::create(task.device,request);
    if(request.dataTransferHint==vsg::COMPILE_TRAVERSAL_USE_TRANSFER_TASK)
        for(auto& c:work->contexts)c->transferTask=task.transferTask;
    for(auto& graph:task.commandGraphs) {
        graph->maxSlots=request.maxSlots;
        graph->accept(*work);
    }
    finish(*work);
    task.transferTask->assign(request.dynamicData);
    compileManager=std::make_shared<SceneCompiler>(task);
    vsg::CompileResult result;
    result.result=VK_SUCCESS;
    return result;
}
void SceneFrameExecutor::publish(const vsg::CompileResult& result) {
    if(!result)throw std::runtime_error(result.message);
    prepareBins(result.views);
    for(auto& task:recordAndSubmitTasks) {
        if(result.dynamicData)task->transferTask->assign(result.dynamicData);
        for(auto& graph:task->commandGraphs)graph->maxSlots.update(result.maxSlots);
    }
}
bool SceneFrameExecutor::advanceToNextFrame() {
    if(!running_)return false;
    auto now=vsg::clock::now();
    stamp_=vsg::FrameStamp::create(now,stamp_->frameCount+1,std::chrono::duration<double>(now-start_).count());
    for(auto& task:recordAndSubmitTasks)task->advance();
    return true;
}
VkResult SceneFrameExecutor::waitForFences(size_t slot,uint64_t timeout) {
    for(auto& task:recordAndSubmitTasks) {
        auto fence=task->fence(slot);
        if(!fence||!fence->hasDependencies())continue;
        const auto status=fence->wait(timeout);
        if(status!=VK_SUCCESS)return status;
    }
    return VK_SUCCESS;
}
void SceneFrameExecutor::deviceWaitIdle() {
    for(auto& task:recordAndSubmitTasks)for(auto& queue:task->device->getQueues())
        if(queue->waitIdle()!=VK_SUCCESS)throw std::runtime_error("failed to drain scene queue");
}
void SceneFrameExecutor::assignInstrumentation(vsg::ref_ptr<vsg::Instrumentation> profiler) {
    deviceWaitIdle();
    for(auto& task:recordAndSubmitTasks)task->assignInstrumentation(profiler);
}
}
