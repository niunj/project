#include "SensorDeviceState.h"
#include <rocky_env/SensorRecorderBridge.h>
#include <vsg/vk/Instance.h>
#include <vsg/vk/Queue.h>
#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <string_view>

namespace rockyenv::sensor {
using namespace vsgraysim::render;
namespace {
struct RecorderQueue final : ExternalQueue {
    vsg::ref_ptr<vsg::Device> device;
    vsg::ref_ptr<vsg::Queue> queue;
    explicit RecorderQueue(vsg::Device* host):device(host),queue(host->getQueue(SensorRecorderBridge::queueFamily(*host))) {}
    VkResult submit(const VkSubmitInfo& info) override {return queue->submit(info);}
    VkResult waitIdle() override {return queue->waitIdle();}
};
}
vsg::ref_ptr<vsg::Device> SensorRecorderBridge::attach(std::shared_ptr<VulkanSceneDevice> owner,
                                                       vsg::ref_ptr<vsg::Instance> instance) {
    if(!instance)instance=vsg::Instance::create(owner->instance->vk(),VulkanInstance::apiVersion,owner->instance);
    const auto& adapters=instance->getPhysicalDevices();
    const auto gpu=owner->adapter;
    const auto selected=std::find_if(adapters.begin(),adapters.end(),[&](const auto& p){return p->vk()==gpu.physical;});
    if(selected==adapters.end())throw std::runtime_error("scene adapter no longer available");
    std::vector<uint32_t> families{gpu.graphics};
    if(gpu.present!=VK_QUEUE_FAMILY_IGNORED&&gpu.present!=gpu.graphics)families.push_back(gpu.present);
    return vsg::Device::create(selected->get(),owner->device->vk(),families,owner->extensions,owner);
}
uint32_t SensorRecorderBridge::queueFamily(vsg::Device& recorder) {
    constexpr auto required=VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;
    const auto& queues=recorder.getQueues();
    auto q=std::find_if(queues.begin(),queues.end(),[](const auto& queue){return (queue->queueFlags()&required)==required;});
    if(q==queues.end())throw std::runtime_error("sensor requires an enabled graphics and compute queue");
    return (*q)->queueFamilyIndex();
}
SensorDevicePtr SensorRecorderBridge::share(vsg::Device* recorder) {
    if(!recorder)return {};
    auto s=std::make_shared<SensorDevice::State>();
    s->device=recorder->vk();
    s->physical=recorder->getPhysicalDevice()->vk();
    s->recorder=std::make_shared<RecorderQueue>(recorder);
    s->family=queueFamily(*recorder);
    auto has=[&](std::string_view name){
        for(auto ext:recorder->enabledExtensions)if(ext==name)return true;
        return false;
    };
    s->rt=has(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME)&&has(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME);
    s->timeline=has(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
    s->atomic=has(VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME);
    return SensorDevicePtr(new SensorDevice(std::move(s)));
}
vsg::Device* SensorRecorderBridge::recorder(const SensorDevice& host) {
    auto& s=*host.state_;
    // Native-only consumers never create an instance or device wrapper.
    // Concurrent graph builders must share the same recorder and queue lock.
    std::lock_guard lock(s.mutex);
    if(!s.recorder)s.recorder=std::make_shared<RecorderQueue>(attach(s.owned).get());
    return static_cast<RecorderQueue&>(*s.recorder).device;
}
}
