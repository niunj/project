#pragma once

#include <vulkan/vulkan.h>

namespace vsgraysim::render {

class VulkanGraphicsPipeline {
public:
    VulkanGraphicsPipeline(VkDevice,const VkGraphicsPipelineCreateInfo&);
    ~VulkanGraphicsPipeline();
    VulkanGraphicsPipeline(const VulkanGraphicsPipeline&)=delete;
    VulkanGraphicsPipeline& operator=(const VulkanGraphicsPipeline&)=delete;

    VkPipeline handle() const { return pipeline_; }
private:
    VkDevice device_;
    VkPipeline pipeline_=VK_NULL_HANDLE;
};

}
