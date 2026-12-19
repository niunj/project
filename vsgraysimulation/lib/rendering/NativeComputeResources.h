#pragma once
#include "VoxelGpuAllocator.h"
#include "VoxelFrameContext.h"

#include <vulkan/vulkan.h>

#include <stdexcept>
#include <string>

namespace vsgraysim::render::detail {

inline void checkCompute(VkResult result,const char* operation) {
    if(result!=VK_SUCCESS)throw std::runtime_error(std::string(operation)+" (VkResult "+std::to_string(result)+")");
}

inline uint32_t computeMemoryType(uint32_t compatible,const VkPhysicalDeviceMemoryProperties& properties,
                                  VkMemoryPropertyFlags required,VkMemoryPropertyFlags preferred) {
    uint32_t fallback=VK_MAX_MEMORY_TYPES;
    for(uint32_t index=0;index<properties.memoryTypeCount;++index) {
        const auto flags=properties.memoryTypes[index].propertyFlags;
        if(!(compatible&(1u<<index))||(flags&required)!=required)continue;
        if((flags&preferred)==preferred)return index;
        fallback=index;
    }
    if(fallback==VK_MAX_MEMORY_TYPES)throw std::runtime_error("no compatible memory for native compute resource");
    return fallback;
}

inline bool supportsImageFormat(VkPhysicalDevice physical,VkFormat format,VkFormatFeatureFlags required) {
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(physical,format,&properties);
    return (properties.optimalTilingFeatures&required)==required;
}

inline constexpr VkImageSubresourceRange computeColorRange{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};

class NativeComputeImage {
public:
    NativeComputeImage(VkDevice device,const VkPhysicalDeviceMemoryProperties& memory,VkExtent2D extent,
                       VkFormat format,VkImageUsageFlags usage,uint32_t mipLevels=1,uint32_t volumeDepth=0)
        :range{VK_IMAGE_ASPECT_COLOR_BIT,0,mipLevels,0,1},device_(device) {
        try {
            VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            imageInfo.imageType=volumeDepth?VK_IMAGE_TYPE_3D:VK_IMAGE_TYPE_2D;
            imageInfo.format=format;
            imageInfo.extent={extent.width,extent.height,volumeDepth?volumeDepth:1};
            imageInfo.mipLevels=mipLevels;
            imageInfo.arrayLayers=1;
            imageInfo.samples=VK_SAMPLE_COUNT_1_BIT;
            imageInfo.tiling=VK_IMAGE_TILING_OPTIMAL;
            imageInfo.usage=usage|VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
            checkCompute(vkCreateImage(device_,&imageInfo,nullptr,&image),"create native compute image");
            VkMemoryRequirements requirements{};
            vkGetImageMemoryRequirements(device_,image,&requirements);
            const auto type=computeMemoryType(requirements.memoryTypeBits,memory,0,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            memory_=VoxelGpuAllocator::bindImage(device_,image,type);
            VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            viewInfo.image=image;
            viewInfo.viewType=volumeDepth?VK_IMAGE_VIEW_TYPE_3D:VK_IMAGE_VIEW_TYPE_2D;
            viewInfo.format=format;
            viewInfo.subresourceRange=range;
            checkCompute(vkCreateImageView(device_,&viewInfo,nullptr,&view),"create native compute image view");
        } catch(...) {release();throw;}
    }
    ~NativeComputeImage() {release();}
    NativeComputeImage(const NativeComputeImage&)=delete;
    NativeComputeImage& operator=(const NativeComputeImage&)=delete;

    VkImageSubresourceRange range;
    VkImage image=VK_NULL_HANDLE;
    VkImageView view=VK_NULL_HANDLE;

private:
    void release() noexcept {
        VoxelFrameContext::retire(device_,[d=device_,v=view,i=image,lease=std::move(memory_.lease)]{
            vkDestroyImageView(d,v,nullptr);
            vkDestroyImage(d,i,nullptr);
        });
    }
    VkDevice device_;
    VoxelGpuAllocator::Slice memory_;
};

}
