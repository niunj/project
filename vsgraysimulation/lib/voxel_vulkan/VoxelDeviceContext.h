#pragma once
#include <vsgraysim/foundation/DeviceId.h>
#include <vsgraysim/render/VulkanSceneDevice.h>
#include "VoxelGpuAllocator.h"
#include "GpuComputedResourcePool.h"
#include <mutex>
#include <array>
#include <atomic>

namespace vsgraysim::render {

// Compatible viewports share a device. Window surfaces and presentation
// lifetimes remain independent. Never share across borrowed VkInstances.
class VoxelDeviceContext {
public:
    static std::shared_ptr<VulkanInstance> defaultInstance();
    static std::shared_ptr<VoxelDeviceContext> acquire(std::shared_ptr<VulkanInstance>,VulkanAdapter,
        VulkanWorkload=VulkanWorkload::SceneAndSensors);
    static std::shared_ptr<std::mutex> queueMutex(VkDevice);
    foundation::DeviceId deviceId() const noexcept {return id_;}
    VkPhysicalDevice physical()const noexcept{return physical_;}
    const auto& driverId()const noexcept{return driverId_;}
    VkDevice vk() const{return owner->device->vk();}
    const std::shared_ptr<VulkanSceneDevice>& sceneDevice()const{return owner;}
    uint32_t queueCount()const {return owner->device->universalQueues();}
    VkResult submitLane(uint32_t,const VkSubmitInfo&,VkFence fence={});
    VkResult waitGraphics();
    VkResult submit(const VkSubmitInfo&,VkFence);
    VkResult waitIdle();
    VkResult submitTransfer(const VkSubmitInfo&);
    VkResult submitCompute(const VkSubmitInfo&);
    VkQueue graphics{},present{},transfer{},compute{};
    std::array<uint32_t,2> uploadFamilies{};
    VkPhysicalDeviceVulkan12Features indexing{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
private:
    VoxelDeviceContext(std::shared_ptr<VulkanInstance>,VulkanAdapter,VulkanWorkload);
    VkPhysicalDevice physical_{};
    std::array<uint8_t,VK_UUID_SIZE> driverId_{};
    foundation::DeviceId id_;
    std::shared_ptr<VulkanSceneDevice> owner;
    std::shared_ptr<std::mutex> lock;
    std::mutex transferLock,computeLock;
public:
    VoxelGpuAllocator& allocator;
    GpuComputedResourcePool computed;
    std::atomic_uint32_t viewCount{0};
};
}
