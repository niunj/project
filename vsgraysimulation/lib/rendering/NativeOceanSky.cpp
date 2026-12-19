#include "NativeOceanSky.h"
#include "NativeComputeResources.h"
#include "VulkanComputeDispatch.h"
#include "native_voxel_ocean_sky_comp.h"

#include <cmath>
#include <optional>
#include <span>
#include <stdexcept>

namespace vsgraysim::render {
namespace {

constexpr VkExtent2D extent{512,192};
constexpr auto format=VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto fragment=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
constexpr auto shaderRead=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr float originCell=128.f; // Matches native_voxel_ocean_sky_coords.glsl.

constexpr VkDescriptorSetLayoutBinding bindings[]{
    {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {6,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {7,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}
};

struct CacheKey {
    std::array<uint64_t,2> fingerprint;
    std::array<float,2> origin;
    bool operator==(const CacheKey&) const=default;
};

VkPhysicalDeviceMemoryProperties memoryProperties(VkPhysicalDevice physical) {
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(physical,&properties);
    return properties;
}

}

struct NativeOceanSky::Impl {
    Impl(VkPhysicalDevice physical,VkDevice logical)
        :device(logical),image(logical,memoryProperties(physical),extent,format,0),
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
    detail::NativeComputeImage image;
    VulkanComputeDispatch dispatch;
    VkSampler sampler=VK_NULL_HANDLE;
    std::optional<CacheKey> requested,completed;
};

bool NativeOceanSky::supports(VkPhysicalDevice physical) {
    constexpr auto features=VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return physical&&detail::supportsImageFormat(physical,format,features);
}

NativeOceanSky::NativeOceanSky(VkPhysicalDevice physical,VkDevice device) {
    if(!device||!supports(physical))throw std::invalid_argument("native ocean sky requires sampled linear HDR storage");
    impl_=std::make_unique<Impl>(physical,device);
}

NativeOceanSky::~NativeOceanSky()=default;

void NativeOceanSky::prepare(const VkDescriptorBufferInfo& frame,const PublishedCloudBindings& local,const std::array<uint64_t,2>& fingerprint,
                            const std::array<float,4>& eye) {
    impl_->requested=CacheKey{fingerprint,
        {std::floor(eye[0]/originCell+.5f),std::floor(eye[2]/originCell+.5f)}};
    if(!dirty())return;
    if(!frame.buffer||!frame.range)throw std::invalid_argument("native ocean sky requires the scene frame buffer");
    const VkDescriptorImageInfo output{VK_NULL_HANDLE,impl_->image.view,VK_IMAGE_LAYOUT_GENERAL};
    impl_->dispatch.update(0,std::array{output,local.density,local.optics},std::array{frame,local.field});
}

bool NativeOceanSky::dirty() const noexcept {return impl_->requested!=impl_->completed;}

NativeGraphImage NativeOceanSky::resource() const {
    return {impl_->image.image,impl_->image.range,impl_->completed?shaderRead:VK_IMAGE_LAYOUT_UNDEFINED,
        impl_->completed?VkPipelineStageFlags(fragment|compute):0u,impl_->completed?VkAccessFlags(VK_ACCESS_SHADER_READ_BIT):0u};
}

VkDescriptorImageInfo NativeOceanSky::sampled() const {return {impl_->sampler,impl_->image.view,shaderRead};}

NativeGraphPassId NativeOceanSky::append(NativeFrameGraph& graph,NativeGraphImageId image,NativeGraphBufferId frame,const PublishedCloudResources& local) const {
    NativeGraphPass pass{"integrate shared HDR sky and cloud reflections",{
            {image,{},compute,VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_GENERAL,NativeGraphAccess::Write}},
        {{frame,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,NativeGraphAccess::Read}},
        {},[dispatch=&impl_->dispatch](VkCommandBuffer commands) {
            dispatch->bind(commands);
            dispatch->dispatch(commands,0,{extent.width/8,extent.height/8,1});
        }};
    local.read(pass,compute,true);
    return graph.addPass(std::move(pass));
}

void NativeOceanSky::commit() noexcept {impl_->completed=impl_->requested;}

}
