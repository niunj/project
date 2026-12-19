#pragma once

#include "VulkanGraphicsPipeline.h"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <memory>
#include <span>

namespace vsgraysim::render {

// Owns the graphics pipeline and its immutable attachment input bindings.
// The frame plan supplies the render scope and synchronizes sampled images.
class VulkanFullscreenPass {
public:
    VulkanFullscreenPass(VkDevice,VkRenderPass,VkSampleCountFlagBits,uint32_t colorAttachments,
                         std::span<const uint32_t> vertex,std::span<const uint32_t> fragment,
                         std::span<const VkDescriptorImageInfo>,VkDescriptorBufferInfo);
    ~VulkanFullscreenPass();
    VulkanFullscreenPass(const VulkanFullscreenPass&)=delete;
    VulkanFullscreenPass& operator=(const VulkanFullscreenPass&)=delete;
    void draw(VkCommandBuffer,VkExtent2D) const;
private:
    void release() noexcept;
    VkDevice device_;
    VkDescriptorSetLayout bindings_=VK_NULL_HANDLE;
    VkDescriptorPool pool_=VK_NULL_HANDLE;
    VkDescriptorSet resources_=VK_NULL_HANDLE;
    VkPipelineLayout layout_=VK_NULL_HANDLE;
    std::unique_ptr<VulkanGraphicsPipeline> pipeline_;
};

}
