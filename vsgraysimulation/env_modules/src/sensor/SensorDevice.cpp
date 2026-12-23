#include "SensorDeviceState.h"
#include "VoxelDeviceContext.h"
#include <tasks/GpuDevices.h>
#include <tasks/GpuTaskRuntime.h>
#include <algorithm>
#include <string_view>

namespace rockyenv::sensor {
using namespace vsgraysim::render;
SensorDevice::SensorDevice(std::shared_ptr<State> s):state_(std::move(s)) {}
VkDevice SensorDevice::vk() const {return state_->device;}
VkPhysicalDevice SensorDevice::physical() const {return state_->physical;}
uint32_t SensorDevice::queueFamily() const {return state_->family;}
bool SensorDevice::rayTracing() const {return state_->rt;}
bool SensorDevice::sharedFloatAdd() const {return state_->atomic;}
SensorDevicePtr SensorDevice::create(bool validation) {
    auto instance=validation?std::make_shared<VulkanInstance>(std::span<const char* const>{},true)
                            :VoxelDeviceContext::defaultInstance();
    auto s=std::make_shared<State>();
    s->context=VoxelDeviceContext::acquire(instance,vsgraysim::gpu_tasks::choose(instance->vk(),vsgraysim::gpu_tasks::Role::Measurement).adapter);
    auto native=s->context->sceneDevice();
    s->device=native->device->vk();
    s->physical=native->adapter.physical;
    s->family=native->adapter.graphics;
    s->rt=native->rayTracing;
    s->atomic=native->sharedFloatAdd;
    s->timeline=std::any_of(native->extensions.begin(),native->extensions.end(),[](auto e){
        return std::string_view(e)==VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME;
    });
    s->owned=std::move(native);
    return SensorDevicePtr(new SensorDevice(std::move(s)));
}
std::unique_ptr<vsgraysim::gpu_tasks::TaskRuntime> SensorDevice::taskRuntime() const {
    if(state_->recorder||!state_->context)return {};
    return std::make_unique<vsgraysim::gpu_tasks::TaskRuntime>(state_->context);
}
bool SensorDevice::timeline() const {return state_->timeline;}
VkResult SensorDevice::submit(const VkSubmitInfo& info) const {
    auto& s=*state_;
    std::lock_guard lock(s.mutex);
    if(s.recorder)return s.recorder->submit(info);
    return s.context->submit(info,VK_NULL_HANDLE);
}
VkResult SensorDevice::waitIdle() const {
    auto& s=*state_;
    std::lock_guard lock(s.mutex);
    if(s.recorder)return s.recorder->waitIdle();
    return s.context->waitGraphics();
}
}
