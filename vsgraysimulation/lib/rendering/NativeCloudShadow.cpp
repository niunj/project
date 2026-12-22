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
constexpr VkDescriptorSetLayoutBinding bindings[]{
    {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {6,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {8,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}
};

void require(VkResult result,const char* operation) {
    if(result!=VK_SUCCESS)throw std::runtime_error(std::string(operation)+" (VkResult "+std::to_string(result)+")");
}

VkFormatFeatureFlags featuresFor(VkPhysicalDevice physical) {
    VkFormatProperties properties{};
    if(physical)vkGetPhysicalDeviceFormatProperties(physical,format,&properties);
    return properties.optimalTilingFeatures;
}

}

struct NativeCloudShadow::Impl {
    Impl(VkPhysicalDevice physical,VkDevice logical)
        :device(logical),dispatch(device,native_voxel_cloud_shadow_comp,bindings,1,sizeof(ShadowPush)) {
        try {
            const auto features=featuresFor(physical);
            if((features&requiredFeatures)!=requiredFeatures)
                throw std::runtime_error("native cloud shadow requires RGBA16F storage and sampled images");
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
    }

    VkDevice device;
    VulkanComputeDispatch dispatch;
    VkSampler sampler=VK_NULL_HANDLE;
};

bool NativeCloudShadow::supports(VkPhysicalDevice physical) {
    return (featuresFor(physical)&requiredFeatures)==requiredFeatures;
}

NativeCloudShadow::NativeCloudShadow(VkPhysicalDevice physical,VkDevice device)
    :impl_(std::make_unique<Impl>(physical,device)) {}

NativeCloudShadow::~NativeCloudShadow()=default;

VkDescriptorImageInfo NativeCloudShadow::sampled(VkImageView view) const {
    return {impl_->sampler,view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
}

void NativeCloudShadow::prepare(const VkDescriptorBufferInfo& frame,const PublishedCloudBindings& local,
                                VkImageView view,const VkDescriptorImageInfo& history) {
    if(!frame.buffer||!frame.range)throw std::invalid_argument("native cloud shadows require the scene frame buffer");
    const VkDescriptorImageInfo output{VK_NULL_HANDLE,view,VK_IMAGE_LAYOUT_GENERAL};
    impl_->dispatch.update(0,std::array{output,local.density,history},std::array{frame,local.field});
}

NativeGraphPass NativeCloudShadow::producer(NativeGraphImageId image,NativeGraphBufferId frame,const PublishedCloudResources& local,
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
    return pass;
}

}
