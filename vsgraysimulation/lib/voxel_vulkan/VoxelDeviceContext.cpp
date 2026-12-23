#include "VoxelDeviceContext.h"
#include <map>
#include <algorithm>
#include <stdexcept>
#include <tuple>
namespace vsgraysim::render {
std::shared_ptr<VulkanInstance> VoxelDeviceContext::defaultInstance() {
    static std::weak_ptr<VulkanInstance> shared;
    static std::mutex mutex;
    std::lock_guard guard(mutex);
    if(auto p=shared.lock())return p;
    auto p=std::make_shared<VulkanInstance>();
    shared=p;
    return p;
}
std::shared_ptr<VoxelDeviceContext> VoxelDeviceContext::acquire(std::shared_ptr<VulkanInstance> instance,VulkanAdapter adapter,VulkanWorkload workload) {
    if(!instance||!adapter.physical)throw std::invalid_argument("missing Vulkan instance or physical device");
    using Key=std::tuple<VkInstance,VkPhysicalDevice,uint32_t,uint32_t,uint32_t,uint32_t,VulkanWorkload>;
    static std::map<Key,std::weak_ptr<VoxelDeviceContext>> contexts;
    static std::mutex mutex;
    std::lock_guard guard(mutex);
    std::erase_if(contexts,[](auto& entry){return entry.second.expired();});
    Key key{instance->vk(),adapter.physical,adapter.graphics,adapter.present,adapter.transfer,adapter.compute,VulkanWorkload::SceneAndSensors};
    if(auto full=contexts.find(key);full!=contexts.end())
        if(auto shared=full->second.lock())return shared;
    std::get<VulkanWorkload>(key)=workload;
    auto& entry=contexts[key];
    if(auto p=entry.lock())return p;
    auto p=std::shared_ptr<VoxelDeviceContext>(new VoxelDeviceContext(std::move(instance),adapter,workload));
    entry=p;
    return p;
}
std::shared_ptr<std::mutex> VoxelDeviceContext::queueMutex(VkDevice device) {
    static std::map<VkDevice,std::weak_ptr<std::mutex>> locks;
    static std::mutex mutex;
    std::lock_guard guard(mutex);
    std::erase_if(locks,[](auto& entry){return entry.second.expired();});
    auto& entry=locks[device];
    if(auto p=entry.lock())return p;
    auto p=std::make_shared<std::mutex>();
    entry=p;
    return p;
}
VoxelDeviceContext::VoxelDeviceContext(std::shared_ptr<VulkanInstance> instance,VulkanAdapter a,VulkanWorkload workload)
    :physical_(a.physical),owner(std::make_shared<VulkanSceneDevice>(std::move(instance),a,
        a.present!=VK_QUEUE_FAMILY_IGNORED,workload)),lock(queueMutex(vk())),allocator(*owner->allocator) {
    features.features=owner->features;
    indexing=owner->indexing;
    VkPhysicalDeviceIDProperties identity{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&identity};
    vkGetPhysicalDeviceProperties2(a.physical,&props);
    static_assert(VK_UUID_SIZE==sizeof(id_.uuid));
    std::copy_n(identity.deviceUUID,VK_UUID_SIZE,id_.uuid.begin());
    std::copy_n(identity.driverUUID,VK_UUID_SIZE,driverId_.begin());
    vkGetDeviceQueue(vk(),a.graphics,0,&graphics);
    if(a.compute!=VK_QUEUE_FAMILY_IGNORED&&a.compute!=a.graphics&&a.compute!=a.transfer&&a.compute!=a.present)
        vkGetDeviceQueue(vk(),a.compute,0,&compute);
    uploadFamilies={a.graphics,a.transfer};
    if(a.transfer!=VK_QUEUE_FAMILY_IGNORED&&a.transfer!=a.graphics)
        vkGetDeviceQueue(vk(),a.transfer,0,&transfer);
    if(a.present!=VK_QUEUE_FAMILY_IGNORED)vkGetDeviceQueue(vk(),a.present,0,&present);
}
VkResult VoxelDeviceContext::submitLane(uint32_t lane,const VkSubmitInfo& info,VkFence fence) {
    if(lane>=queueCount())return VK_ERROR_FEATURE_NOT_PRESENT;
    if(!lane)return submit(info,fence);
    VkQueue queue{};
    vkGetDeviceQueue(vk(),owner->adapter.graphics,lane,&queue);
    // Keep device-idle and external users synchronized. This lock covers only
    // vkQueueSubmit, never the execution of the work on the GPU.
    std::lock_guard guard(*lock);
    return vkQueueSubmit(queue,1,&info,fence);
}
VkResult VoxelDeviceContext::submit(const VkSubmitInfo& info,VkFence fence) {
    std::lock_guard guard(*lock);
    return vkQueueSubmit(graphics,1,&info,fence);
}
VkResult VoxelDeviceContext::submitTransfer(const VkSubmitInfo& info) {
    if(!transfer)return VK_ERROR_FEATURE_NOT_PRESENT;
    std::lock_guard guard(transferLock);
    return vkQueueSubmit(transfer,1,&info,VK_NULL_HANDLE);
}
VkResult VoxelDeviceContext::submitCompute(const VkSubmitInfo& info) {
    if(!compute)return VK_ERROR_FEATURE_NOT_PRESENT;
    std::lock_guard guard(computeLock);
    return vkQueueSubmit(compute,1,&info,VK_NULL_HANDLE);
}
VkResult VoxelDeviceContext::waitGraphics() {
    std::lock_guard guard(*lock);
    return vkQueueWaitIdle(graphics);
}
VkResult VoxelDeviceContext::waitIdle() {
    std::scoped_lock guard(*lock,transferLock,computeLock);
    return vkDeviceWaitIdle(vk());
}
}
