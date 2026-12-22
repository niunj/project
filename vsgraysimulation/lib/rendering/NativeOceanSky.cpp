#include "NativeOceanSky.h"
#include "NativeComputeResources.h"
#include "VulkanComputeDispatch.h"
#include "native_voxel_ocean_sky_comp.h"

#include <span>
#include <stdexcept>

namespace vsgraysim::render {
namespace {

constexpr VkExtent2D extent{512,192};
constexpr auto format=VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto shaderRead=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

constexpr VkDescriptorSetLayoutBinding bindings[]{
    {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {6,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {7,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {13,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {14,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}
};

}

struct NativeOceanSky::Impl {
    Impl(VkDevice logical)
        :device(logical),
         dispatch(logical,native_voxel_ocean_sky_comp,bindings,1) {
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter=info.minFilter=VK_FILTER_LINEAR;
        info.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU=VK_SAMPLER_ADDRESS_MODE_REPEAT;
        info.addressModeV=info.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.maxAnisotropy=1.f;
        detail::checkCompute(vkCreateSampler(device,&info,nullptr,&sampler),"create native ocean sky sampler");
    }

    ~Impl() {vkDestroySampler(device,sampler,nullptr);}

    VkDevice device;
    VkImageView view{};
    VulkanComputeDispatch dispatch;
    VkSampler sampler=VK_NULL_HANDLE;
};

bool NativeOceanSky::supports(VkPhysicalDevice physical) {
    constexpr auto features=VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return physical&&detail::supportsImageFormat(physical,format,features);
}

NativeOceanSky::NativeOceanSky(VkPhysicalDevice physical,VkDevice device) {
    if(!device||!supports(physical))throw std::invalid_argument("native ocean sky requires sampled linear HDR storage");
    impl_=std::make_unique<Impl>(device);
}

NativeOceanSky::~NativeOceanSky()=default;

void NativeOceanSky::prepare(const VkDescriptorBufferInfo& frame,const PublishedCloudBindings& local,VkImageView view,bool needsCompute) {
    impl_->view=view;
    if(!needsCompute)return;
    if(!frame.buffer||!frame.range)throw std::invalid_argument("native ocean sky requires the scene frame buffer");
    const VkDescriptorImageInfo output{VK_NULL_HANDLE,impl_->view,VK_IMAGE_LAYOUT_GENERAL};
    impl_->dispatch.update(0,std::array{output,local.density,local.optics},std::array{frame,local.field,local.columns,local.scattering});
}

VkDescriptorImageInfo NativeOceanSky::sampled() const {return {impl_->sampler,impl_->view,shaderRead};}

NativeGraphPass NativeOceanSky::producer(NativeGraphImageId image,NativeGraphBufferId frame,const PublishedCloudResources& local) const {
    NativeGraphPass pass{"integrate shared HDR sky and cloud reflections",{
            {image,{},compute,VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_GENERAL,NativeGraphAccess::Write}},
        {{frame,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,NativeGraphAccess::Read}},
        {},[dispatch=&impl_->dispatch](VkCommandBuffer commands) {
            dispatch->bind(commands);
            dispatch->dispatch(commands,0,{extent.width/8,extent.height/8,1});
        }};
    local.read(pass,compute,true);
    return pass;
}

}
