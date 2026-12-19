#include "VulkanDepthPyramid.h"
#include "VulkanComputeDispatch.h"
#include <algorithm>
#include <array>
#include <bit>
#include <stdexcept>
#include <string>

namespace vsgraysim::render {
namespace {
void check(VkResult result,const char* operation) {
    if(result!=VK_SUCCESS)
        throw std::runtime_error(std::string(operation)+" (VkResult "+std::to_string(result)+")");
}
}

VulkanDepthPyramid::VulkanDepthPyramid(VkDevice device,VkImageView opaqueDepth,VkImage pyramid,
    VkExtent2D extent,uint32_t levels,std::span<const uint32_t> shader)
    :device_(device),extent_(extent) {
    if(!device||!opaqueDepth||!pyramid||!extent.width||!extent.height||shader.empty()||
       levels!=std::bit_width(std::max(extent.width,extent.height)))
        throw std::invalid_argument("invalid Vulkan depth pyramid");
    try {
        VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sampler.magFilter=sampler.minFilter=VK_FILTER_NEAREST;
        sampler.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU=sampler.addressModeV=sampler.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        check(vkCreateSampler(device_,&sampler,nullptr,&sampler_),"create depth sampler");

        const std::array<VkDescriptorSetLayoutBinding,2> bindings{{
            {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,&sampler_},
            {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}}};
        compute_=std::make_unique<VulkanComputeDispatch>(device_,shader,bindings,levels);
        views_.resize(levels);
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image=pyramid;
        view.viewType=VK_IMAGE_VIEW_TYPE_2D;
        view.format=VK_FORMAT_R32_SFLOAT;
        for(uint32_t level=0;level<levels;++level) {
            view.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,level,1,0,1};
            check(vkCreateImageView(device_,&view,nullptr,&views_[level]),"create depth mip view");
            const VkDescriptorImageInfo input{VK_NULL_HANDLE,level?views_[level-1]:opaqueDepth,
                level?VK_IMAGE_LAYOUT_GENERAL:VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
            const VkDescriptorImageInfo output{VK_NULL_HANDLE,views_[level],VK_IMAGE_LAYOUT_GENERAL};
            compute_->update(level,std::array{input,output});
        }
    } catch(...) {
        release();
        throw;
    }
}

VulkanDepthPyramid::~VulkanDepthPyramid() { release(); }

void VulkanDepthPyramid::release() noexcept {
    compute_.reset();
    for(const auto view:views_)vkDestroyImageView(device_,view,nullptr);
    vkDestroySampler(device_,sampler_,nullptr);
}

void VulkanDepthPyramid::bind(VkCommandBuffer command) const {
    compute_->bind(command);
}

void VulkanDepthPyramid::dispatch(VkCommandBuffer command,uint32_t level) const {
    const uint32_t width=std::max(1u,extent_.width>>level),height=std::max(1u,extent_.height>>level);
    compute_->dispatch(command,level,{(width+7)/8,(height+7)/8,1});
}

}
