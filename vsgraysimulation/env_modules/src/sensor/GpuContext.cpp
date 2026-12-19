#include "SensorReadback.h"
#include <rocky_env/SensorSubmission.h>
#include <rocky_env/GpuContext.h>
#include <rocky_env/SensorRecorderBridge.h>
#include <vsg/all.h>
#include <stdexcept>
#include <cstring>
#include <map>
#include <algorithm>

namespace rockyenv::sensor {
namespace {
void check(VkResult result,const char* operation) {
    if(result!=VK_SUCCESS) throw std::runtime_error(std::string(operation)+": Vulkan error "+std::to_string(result));
}
}
struct GpuContext::Impl {
    SensorDevicePtr session;
    bool rt=false,radar=false;
    bool submissionPending=false;
    uint64_t submissionTimeoutNs=60000000000ull;
    std::string name;
    std::map<vsg::ref_ptr<vsg::CommandGraph>,vsg::ref_ptr<vsg::TransferTask>> tasks;
    std::unique_ptr<SensorSubmission> submission;
    uint64_t executionSubmissions=0;
    SensorReadback staging;

};
GpuContext::GpuContext():impl_(std::make_unique<Impl>()) {}
GpuContext::~GpuContext() { try { clearGraphs(); } catch(...) {} }
void GpuContext::initialize(bool validation,SensorDevicePtr shared) try {
    if(impl_->session)throw std::logic_error("GPU context already initialized");
    if(shared&&validation)throw std::invalid_argument("enable validation on the host device before sharing it");
    auto host=shared?std::move(shared):SensorDevice::create(validation);
    if(host->rayTracing()&&!vkGetDeviceProcAddr(host->vk(),"vkGetBufferDeviceAddressKHR"))
        throw std::runtime_error("RT device has no buffer device address entry point");
    VkPhysicalDeviceProperties info{};
    vkGetPhysicalDeviceProperties(host->physical(),&info);
    impl_->name=info.deviceName;
    if(info.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU)impl_->submissionTimeoutNs=300000000000ull;
    impl_->rt=host->rayTracing();
    impl_->radar=host->sharedFloatAdd();
    impl_->submission=std::make_unique<SensorSubmission>(host);
    impl_->session=std::move(host);
} catch(const vsg::Exception& error) { throw std::runtime_error(error.message+" ("+std::to_string(error.result)+")"); }
SensorDevicePtr GpuContext::session() const {return impl_->session;}
uint32_t GpuContext::queueFamily() const {
    if(!impl_->session)throw std::logic_error("sensor device is not initialized");
    return impl_->session->queueFamily();
}
bool GpuContext::rayTracing() const { return impl_->rt; }
bool GpuContext::radarSupported() const { return impl_->radar; }
const std::string& GpuContext::deviceName() const { return impl_->name; }
void GpuContext::waitIdle() { if(impl_->session)check(impl_->session->waitIdle(),"wait GPU queue idle"); }
void GpuContext::clearGraphs() {
    // Normal batches retire at the timeline wait. Drain only on failure.
    if(impl_->submissionPending) waitIdle();
    impl_->submissionPending=false;
    impl_->tasks.clear();
}
void GpuContext::compile(vsg::ref_ptr<vsg::CommandGraph> graph) {
    if(!graph||graph->window||!graph->device||graph->device.get()!=recordingDevice(*this)||
       graph->queueFamily<0||uint32_t(graph->queueFamily)!=queueFamily())
        throw std::invalid_argument("offscreen graph must use the session device and queue");
    const auto& host=graph->device;
    auto requirements=vsg::CollectResourceRequirements::create(); graph->accept(*requirements);
    graph->maxSlots=requirements->requirements.maxSlots;
    auto transfer=vsg::TransferTask::create(host,1);
    const auto family=uint32_t(graph->queueFamily);
    transfer->transferQueue=host->getQueue(family);
    auto compiler=vsg::CompileTraversal::create(host,requirements->requirements);
    for(auto& context:compiler->contexts) {
        context->transferTask=transfer;
        context->graphicsQueue=host->getQueue(family);
        context->commandPool=vsg::CommandPool::create(host,family);
    }
    graph->accept(*compiler);
    if(compiler->record()) compiler->waitForCompletion();
    transfer->assign(requirements->requirements.dynamicData);
    impl_->tasks[graph]=std::move(transfer);
}
void GpuContext::execute(vsg::ref_ptr<vsg::CommandGraph> graph) {
    executeBatch({std::move(graph)});
}
uint64_t GpuContext::executionSubmissions()const{return impl_->executionSubmissions;}
void GpuContext::executeBatch(const std::vector<vsg::ref_ptr<vsg::CommandGraph>>& graphs){
    if(graphs.empty())return;
    if(impl_->submissionPending)throw std::logic_error("previous sensor batch has not retired");
    std::vector<vsg::ref_ptr<vsg::TransferTask>> uploads;
    for(const auto& graph:graphs) {
        const auto found=impl_->tasks.find(graph);
        if(found==impl_->tasks.end())throw std::logic_error("compile every equipment graph before batch execution");
        if(std::find(uploads.begin(),uploads.end(),found->second)!=uploads.end())
            throw std::invalid_argument("duplicate mutable graph in equipment batch");
        uploads.push_back(found->second);
    }
    // The compatibility recorder increments this lease when it starts a
    // command buffer. A single timeline wait retires the entire ordered batch,
    // including early/late transfers. No binary completion handshake is needed
    // because the caller cannot change data or submit again before retirement.
    std::vector<vsg::ref_ptr<vsg::CommandBuffer>> held;
    std::vector<vsg::ref_ptr<vsg::Semaphore>> signals;
    auto retire=[&]{
        for(auto& cb:held)cb->numDependentSubmissions().fetch_sub(1);
        impl_->submissionPending=false;
    };
    impl_->submissionPending=true;
    try {
        for(size_t i=0;i<graphs.size();++i) {
            VkSemaphore waits[2]{};
            VkPipelineStageFlags stages[2]{};
            uint32_t count=0;
            auto upload=[&](vsg::TransferTask::TransferMask when) {
                auto result=uploads[i]->transferData(when);
                check(result.result,"upload sensor data");
                if(auto sem=result.dataTransferredSemaphore) {
                    signals.push_back(sem);
                    waits[count]=sem->vk();
                    stages[count++]=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
                }
            };
            upload(vsg::TransferTask::TRANSFER_BEFORE_RECORD_TRAVERSAL);
            auto recorded=vsg::RecordedCommandBuffers::create();
            graphs[i]->record(recorded,{},{});
            upload(vsg::TransferTask::TRANSFER_AFTER_RECORD_TRAVERSAL);
            std::vector<VkCommandBuffer> commands;
            for(auto& cb:recorded->buffers()) {
                held.push_back(cb);
                if(cb->level()==VK_COMMAND_BUFFER_LEVEL_PRIMARY)commands.push_back(cb->vk());
            }
            VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            info.waitSemaphoreCount=count;
            info.pWaitSemaphores=waits;
            info.pWaitDstStageMask=stages;
            info.commandBufferCount=uint32_t(commands.size());
            info.pCommandBuffers=commands.data();
            impl_->submission->enqueue(info);
            ++impl_->executionSubmissions;
        }
        impl_->submission->wait(impl_->submissionTimeoutNs);
    } catch(...) {
        waitIdle();
        retire();
        throw;
    }
    retire();
}
void GpuContext::readbackBatch(const std::vector<Readback>& requests) {
    if(requests.empty())return;
    if(impl_->submissionPending)throw std::logic_error("cannot recycle an unfinished sensor batch");
    auto* host=recordingDevice(*this);
    if(!host)throw std::logic_error("initialize the sensor device before readback");
    std::vector<SensorReadback::Source> sources;
    sources.reserve(requests.size());
    for(const auto& request:requests) {
        if(bool(request.image)==bool(request.buffer))throw std::invalid_argument("expected one readback source");
        auto& src=sources.emplace_back();
        src.destination=request.destination;
        src.bytes=request.bytes;
        if(request.image) {
            if(!request.image->image)throw std::invalid_argument("missing readback image");
            auto& image=*request.image->image;
            src.image=image.vk(host->deviceID);
            src.range=request.image->subresourceRange;
            src.format=image.format;
            src.extent=image.extent;
            src.layout=request.layout;
            if(src.range.baseMipLevel>=image.mipLevels||src.range.baseArrayLayer>=image.arrayLayers||
               image.samples!=VK_SAMPLE_COUNT_1_BIT||!(image.usage&VK_IMAGE_USAGE_TRANSFER_SRC_BIT))
                throw std::invalid_argument("invalid sensor image transfer source");
        } else {
            src.buffer=request.buffer->vk(host->deviceID);
            src.capacity=request.buffer->size;
            if(!(request.buffer->usage&VK_BUFFER_USAGE_TRANSFER_SRC_BIT))
                throw std::invalid_argument("invalid sensor buffer transfer source");
        }
    }
    impl_->staging.copy(*impl_->session,*impl_->submission,sources,impl_->submissionTimeoutNs);
}
}
