#pragma once

#include <vulkan/vulkan.h>
#include <memory>
#include <span>
#include <vector>

namespace vsgraysim::render {
class VulkanComputeDispatch;

// Owns the compute pipeline, per-level image views and descriptors. The
// caller owns the two images and their dependency plans.
class VulkanDepthPyramid {
public:
    VulkanDepthPyramid(VkDevice,VkImageView opaqueDepth,VkImage pyramid,VkExtent2D,uint32_t levels,
                       std::span<const uint32_t> shader);
    ~VulkanDepthPyramid();
    VulkanDepthPyramid(const VulkanDepthPyramid&)=delete;
    VulkanDepthPyramid& operator=(const VulkanDepthPyramid&)=delete;
    void bind(VkCommandBuffer) const;
    void dispatch(VkCommandBuffer,uint32_t level) const;

private:
    void release() noexcept;
    VkDevice device_;
    VkExtent2D extent_;
    VkSampler sampler_=VK_NULL_HANDLE;
    std::unique_ptr<VulkanComputeDispatch> compute_;
    std::vector<VkImageView> views_;
};

}
