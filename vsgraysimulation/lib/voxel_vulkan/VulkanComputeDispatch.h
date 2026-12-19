#pragma once

#include <vulkan/vulkan.h>
#include <cstddef>
#include <span>
#include <vector>

namespace vsgraysim::render {

// A pipeline and its fixed resource variants. Callers publish resource
// contents and prepare image layouts before dispatching.
class VulkanComputeDispatch {
public:
    VulkanComputeDispatch(VkDevice,std::span<const uint32_t> shader,
                          std::span<const VkDescriptorSetLayoutBinding>,uint32_t variants,uint32_t pushBytes=0);
    ~VulkanComputeDispatch();
    VulkanComputeDispatch(const VulkanComputeDispatch&)=delete;
    VulkanComputeDispatch& operator=(const VulkanComputeDispatch&)=delete;

    void update(uint32_t slot,std::span<const VkDescriptorImageInfo>,
                std::span<const VkDescriptorBufferInfo> buffers={}) const;
    void dispatchIndirect(VkCommandBuffer,uint32_t slot,VkBuffer commands,VkDeviceSize offset=0,
                          std::span<const std::byte> push={}) const;
    uint32_t addKernel(std::span<const uint32_t> shader);
    void bind(VkCommandBuffer,uint32_t kernel=0) const;
    void dispatch(VkCommandBuffer,uint32_t slot,VkExtent3D groups,
                  std::span<const std::byte> push={}) const;

private:
    void release() noexcept;
    VkDevice device_;
    VkDescriptorSetLayout setLayout_=VK_NULL_HANDLE;
    VkPipelineLayout layout_=VK_NULL_HANDLE;
    std::vector<VkPipeline> pipelines_;
    VkDescriptorPool pool_=VK_NULL_HANDLE;
    std::vector<VkDescriptorSet> sets_;
    mutable std::vector<uint32_t> active_;
    std::vector<VkDescriptorSetLayoutBinding> bindings_;
    uint32_t pushBytes_;
};

}
