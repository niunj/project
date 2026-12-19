#include <vsgraysim/render/VulkanSceneDevice.h>
#include "VoxelGpuAllocator.h"
#include <algorithm>
#include <stdexcept>
#include <string_view>

namespace vsgraysim::render {
VulkanSceneDevice::VulkanSceneDevice(std::shared_ptr<VulkanInstance> host,VulkanAdapter gpu,bool presentation,VulkanWorkload workload)
    :instance(std::move(host)),adapter(gpu) {
    if(!instance||!gpu.physical||gpu.graphics==VK_QUEUE_FAMILY_IGNORED ||
       (presentation && gpu.present==VK_QUEUE_FAMILY_IGNORED))
        throw std::invalid_argument("invalid scene adapter");
    std::vector<VkExtensionProperties> available;
    VkResult status;
    do {
        uint32_t count=0;
        if(vkEnumerateDeviceExtensionProperties(gpu.physical,nullptr,&count,nullptr)!=VK_SUCCESS)
            throw std::runtime_error("cannot enumerate scene device extensions");
        available.resize(count);
        status=vkEnumerateDeviceExtensionProperties(gpu.physical,nullptr,&count,available.data());
        available.resize(count);
    } while(status==VK_INCOMPLETE);
    if(status!=VK_SUCCESS)throw std::runtime_error("cannot read scene device extensions");
    auto has=[&](std::string_view name) {
        return std::any_of(available.begin(),available.end(),[&](const auto& e){return e.extensionName==name;});
    };
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rt{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR};
    VkPhysicalDeviceAccelerationStructureFeaturesKHR acceleration{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
    VkPhysicalDeviceVulkan12Features capabilities{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    VkPhysicalDeviceShaderAtomicFloatFeaturesEXT atomic{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_FEATURES_EXT};
    VkPhysicalDeviceFeatures2 supported{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    supported.pNext=&rt;rt.pNext=&acceleration;acceleration.pNext=&capabilities;capabilities.pNext=&atomic;
    vkGetPhysicalDeviceFeatures2(gpu.physical,&supported);
    rayTracing=workload==VulkanWorkload::SceneAndSensors&&has(VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME)&&has(VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME)&&
        has(VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME)&&has(VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME)&&
        rt.rayTracingPipeline&&acceleration.accelerationStructure&&capabilities.bufferDeviceAddress;
    sharedFloatAdd=workload==VulkanWorkload::SceneAndSensors&&has(VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME)&&atomic.shaderSharedFloat32AtomicAdd;
    VkPhysicalDeviceFeatures2 enabled{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    features=enabled.features=supported.features;
    if(features.multiDrawIndirect&&features.drawIndirectFirstInstance) {
        indexing.shaderSampledImageArrayNonUniformIndexing=capabilities.shaderSampledImageArrayNonUniformIndexing;
        indexing.drawIndirectCount=capabilities.drawIndirectCount;
    }
    enabled.pNext=&indexing;
    if(has(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME))extensions.push_back(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
    if(has(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME)&&has(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME)){
        extensions.push_back(VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME);
        extensions.push_back(VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME);
    }
    if(presentation)extensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    if(rayTracing) {
        extensions.insert(extensions.end(),{VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME,
            VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
            VK_KHR_RAY_TRACING_PIPELINE_EXTENSION_NAME});
        indexing.bufferDeviceAddress=VK_TRUE;
        acceleration={acceleration.sType,&indexing,VK_TRUE};
        rt={rt.sType,&acceleration,VK_TRUE};
        enabled.pNext=&rt;
    }
    if(sharedFloatAdd) {
        extensions.push_back(VK_EXT_SHADER_ATOMIC_FLOAT_EXTENSION_NAME);
        const auto shared=atomic.shaderSharedFloat32Atomics;
        atomic={atomic.sType,enabled.pNext};
        atomic.shaderSharedFloat32Atomics=shared;
        atomic.shaderSharedFloat32AtomicAdd=VK_TRUE;
        enabled.pNext=&atomic;
    }
    if(capabilities.timelineSemaphore&&has(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME)) {
        extensions.push_back(VK_KHR_TIMELINE_SEMAPHORE_EXTENSION_NAME);
        indexing.timelineSemaphore=VK_TRUE;
    }
    device=std::make_shared<VulkanDevice>(instance,adapter,extensions,&enabled);
    allocator=std::make_shared<VoxelGpuAllocator>(adapter.physical,device->vk());
}
}
