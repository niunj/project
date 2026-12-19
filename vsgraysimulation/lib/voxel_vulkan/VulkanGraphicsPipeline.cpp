#include "VulkanPipelineCache.h"
#include "VulkanGraphicsPipeline.h"
#include <stdexcept>
#include <string>

namespace vsgraysim::render {

VulkanGraphicsPipeline::VulkanGraphicsPipeline(VkDevice device,const VkGraphicsPipelineCreateInfo& info)
    :device_(device) {
    const auto result=vkCreateGraphicsPipelines(device_,detail::pipelineCache(device_),1,&info,nullptr,&pipeline_);
    if(result!=VK_SUCCESS) {
        if(pipeline_)vkDestroyPipeline(device_,pipeline_,nullptr);
        throw std::runtime_error("create voxel graphics pipeline (VkResult "+std::to_string(result)+")");
    }
}

VulkanGraphicsPipeline::~VulkanGraphicsPipeline() {
    vkDestroyPipeline(device_,pipeline_,nullptr);
}

}
