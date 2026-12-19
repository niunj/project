#pragma once
#include <vsgraysim/render/VulkanPlatform.h>

namespace vsgraysim::render {
// A display-only worker does not build sensor acceleration structures. Keep
// those extensions for mixed desktop processes and measurement workers.
enum class VulkanWorkload { SceneAndSensors, Display };

// One feature contract for a headless sensor and a shared scene device.
// Extension names have static lifetime. No pointer into the feature chain
// escapes synchronous VkDevice creation.
class VoxelGpuAllocator;
struct VulkanSceneDevice {
    std::shared_ptr<VulkanInstance> instance;
    VulkanAdapter adapter;
    std::shared_ptr<VulkanDevice> device;
    std::shared_ptr<VoxelGpuAllocator> allocator;
    std::vector<const char*> extensions;
    VkPhysicalDeviceFeatures features{};
    VkPhysicalDeviceVulkan12Features indexing{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    bool rayTracing=false;
    bool sharedFloatAdd=false;
    VulkanSceneDevice(std::shared_ptr<VulkanInstance>,VulkanAdapter,bool presentation,
                      VulkanWorkload=VulkanWorkload::SceneAndSensors);
};
}
