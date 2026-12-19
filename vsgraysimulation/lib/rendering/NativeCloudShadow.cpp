#include "VoxelGpuAllocator.h"
#include "NativeCloudShadow.h"
#include "VulkanComputeDispatch.h"
#include "native_voxel_cloud_shadow_comp.h"

#include <algorithm>
#include <cmath>
#include <span>
#include <stdexcept>
#include <string>

namespace vsgraysim::render {
namespace {

struct ShadowPush {std::array<float,4> window;uint32_t phase;};
static_assert(sizeof(ShadowPush)==20);
static_assert(NativeCloudShadow::resolution%16==0&&NativeCloudShadow::localResolution%16==0);
constexpr auto format=VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormatFeatureFlags requiredFeatures=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
constexpr VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
constexpr VkDescriptorSetLayoutBinding bindings[]{
    {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {6,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}
};

void require(VkResult result,const char* operation) {
    if(result!=VK_SUCCESS)throw std::runtime_error(std::string(operation)+" (VkResult "+std::to_string(result)+")");
}

VkFormatFeatureFlags featuresFor(VkPhysicalDevice physical) {
    VkFormatProperties properties{};
    if(physical)vkGetPhysicalDeviceFormatProperties(physical,format,&properties);
    return properties.optimalTilingFeatures;
}

uint32_t memoryType(VkPhysicalDevice physical,uint32_t compatible) {
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(physical,&properties);
    uint32_t fallback=VK_MAX_MEMORY_TYPES;
    for(uint32_t i=0;i<properties.memoryTypeCount;++i) {
        if(!(compatible&(1u<<i)))continue;
        if(properties.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)return i;
        fallback=i;
    }
    if(fallback==VK_MAX_MEMORY_TYPES)throw std::runtime_error("no Vulkan memory type for native cloud shadow field");
    return fallback;
}

}

struct NativeCloudShadow::Impl {
    Impl(VkPhysicalDevice physical,VkDevice logical)
        :device(logical),dispatch(device,native_voxel_cloud_shadow_comp,bindings,1,sizeof(ShadowPush)) {
        try {
            const auto features=featuresFor(physical);
            if((features&requiredFeatures)!=requiredFeatures)
                throw std::runtime_error("native cloud shadow requires RGBA16F storage and sampled images");
            VkImageCreateInfo create{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            create.imageType=VK_IMAGE_TYPE_2D;
            create.format=format;
            create.extent={resolution,resolution+localResolution,1};
            create.mipLevels=1;
            create.arrayLayers=1;
            create.samples=VK_SAMPLE_COUNT_1_BIT;
            create.tiling=VK_IMAGE_TILING_OPTIMAL;
            create.usage=VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
            require(vkCreateImage(device,&create,nullptr,&image),"create native cloud shadow field");

            VkMemoryRequirements needs{};
            vkGetImageMemoryRequirements(device,image,&needs);
            memory=VoxelGpuAllocator::bindImage(device,image,memoryType(physical,needs.memoryTypeBits));

            VkImageViewCreateInfo imageView{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            imageView.image=image;
            imageView.viewType=VK_IMAGE_VIEW_TYPE_2D;
            imageView.format=format;
            imageView.subresourceRange=range;
            require(vkCreateImageView(device,&imageView,nullptr,&view),"create native cloud shadow field view");

            VkSamplerCreateInfo sampling{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            sampling.magFilter=sampling.minFilter=(features&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)
                ?VK_FILTER_LINEAR:VK_FILTER_NEAREST;
            sampling.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
            sampling.addressModeU=sampling.addressModeV=sampling.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            require(vkCreateSampler(device,&sampling,nullptr,&sampler),"create native cloud shadow field sampler");
        } catch(...) {release();throw;}
    }

    ~Impl(){release();}

    void release() noexcept {
        vkDestroySampler(device,sampler,nullptr);
        vkDestroyImageView(device,view,nullptr);
        vkDestroyImage(device,image,nullptr);

    }

    VkDevice device;
    VulkanComputeDispatch dispatch;
    VkImage image=VK_NULL_HANDLE;
    VoxelGpuAllocator::Slice memory;
    VkImageView view=VK_NULL_HANDLE;
    VkSampler sampler=VK_NULL_HANDLE;
};

bool NativeCloudShadow::supports(VkPhysicalDevice physical) {
    return (featuresFor(physical)&requiredFeatures)==requiredFeatures;
}

NativeCloudShadow::NativeCloudShadow(VkPhysicalDevice physical,VkDevice device)
    :impl_(std::make_unique<Impl>(physical,device)) {}

NativeCloudShadow::~NativeCloudShadow()=default;

NativeGraphImage NativeCloudShadow::resource() const {
    return {impl_->image,range,VK_IMAGE_LAYOUT_UNDEFINED,0,0};
}

VkDescriptorImageInfo NativeCloudShadow::sampled() const {
    return {impl_->sampler,impl_->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
}

void NativeCloudShadow::prepare(const VkDescriptorBufferInfo& frame,const PublishedCloudBindings& local) {
    if(!frame.buffer||!frame.range)throw std::invalid_argument("native cloud shadows require the scene frame buffer");
    const VkDescriptorImageInfo output{VK_NULL_HANDLE,impl_->view,VK_IMAGE_LAYOUT_GENERAL};
    impl_->dispatch.update(0,std::array{output,local.density},std::array{frame,local.field});
}

NativeGraphPassId NativeCloudShadow::append(NativeFrameGraph& graph,NativeGraphImageId image,NativeGraphBufferId frame,const PublishedCloudResources& local,
                                           const std::array<float,4>& window,uint32_t phase) const {
    if(phase>6)throw std::invalid_argument("invalid cloud shadow update phase");
    if(window[2]<0.f||!std::all_of(window.begin(),window.end(),[](float value){return std::isfinite(value);}))
        throw std::invalid_argument("invalid native cloud shadow chart");
    constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    NativeGraphPass pass{"integrate directional cloud transmittance",
        {{image,{},compute,VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_GENERAL,NativeGraphAccess::Write}},
        {{frame,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,NativeGraphAccess::Read}},
        {},[dispatch=&impl_->dispatch,window,phase](VkCommandBuffer commands) {
            dispatch->bind(commands);
            const ShadowPush push{window,phase};
            const auto stride=phase?16u:8u;
            dispatch->dispatch(commands,0,{resolution/stride,(resolution+localResolution)/(phase>4?8u:stride),1},
                               std::as_bytes(std::span(&push,1)));
        }};
    local.read(pass,compute,false);
    return graph.addPass(std::move(pass));
}

}
