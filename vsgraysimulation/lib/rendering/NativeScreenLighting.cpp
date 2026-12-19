#include "NativeScreenLighting.h"
#include "NativeComputeResources.h"
#include "VulkanComputeDispatch.h"
#include "VulkanDepthPyramid.h"
#include "native_voxel_screen16_comp.h"
#include "native_voxel_screen32_comp.h"
#include "scene_depth_reduce_comp.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

namespace vsgraysim::render {
namespace {

using detail::NativeComputeImage;
using detail::checkCompute;
using detail::supportsImageFormat;
constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto transfer=VK_PIPELINE_STAGE_TRANSFER_BIT;
constexpr auto shaderRead=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto depthRead=VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
constexpr auto general=VK_IMAGE_LAYOUT_GENERAL;
constexpr auto transferSrc=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
constexpr auto transferDst=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
constexpr VkFormat pyramidFormat=VK_FORMAT_R32_SFLOAT;
constexpr VkFormat auxiliaryFormat=VK_FORMAT_R16G16B16A16_SFLOAT;

struct alignas(16) FrameUniform {
    NativeMatrix clipFromWorld,worldFromClip;
    std::array<float,4> eyeAndGiRange, reflectionRange, sun, incident;
};
static_assert(sizeof(FrameUniform)==192);

class FrameBuffer {
public:
    FrameBuffer(VkDevice device,const VkPhysicalDeviceMemoryProperties& properties):device_(device) {
        try {
            VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            info.size=sizeof(FrameUniform);
            info.usage=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
            checkCompute(vkCreateBuffer(device_,&info,nullptr,&buffer),"create screen lighting frame buffer");
            VkMemoryRequirements requirements{};
            vkGetBufferMemoryRequirements(device_,buffer,&requirements);
            const auto type=detail::computeMemoryType(requirements.memoryTypeBits,properties,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            memory_=VoxelGpuAllocator::bindBuffer(device_,buffer,type,true);
        } catch(...) {release();throw;}
    }
    ~FrameBuffer() {release();}
    FrameBuffer(const FrameBuffer&)=delete;
    FrameBuffer& operator=(const FrameBuffer&)=delete;

    void publish(const FrameUniform& value) {
        std::memcpy(memory_.mapped,&value,sizeof(value));
        if(!memory_.coherent) {
            const auto range=memory_.range();
            checkCompute(vkFlushMappedMemoryRanges(device_,1,&range),"flush screen lighting frame buffer");
        }
    }

    VkBuffer buffer=VK_NULL_HANDLE;

private:
    void release() noexcept {
        vkDestroyBuffer(device_,buffer,nullptr);
    }
    VkDevice device_;
    VoxelGpuAllocator::Slice memory_;
};

std::span<const uint32_t> screenKernel(VkFormat format) {
    if(format==VK_FORMAT_R16G16B16A16_SFLOAT)return native_voxel_screen16_comp;
    return native_voxel_screen32_comp;
}

constexpr auto screenBindings=[] {
    std::array<VkDescriptorSetLayoutBinding,9> result{};
    result[0]={0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    for(uint32_t index=1;index<8;++index)
        result[index]={index,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    result[8]={8,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    return result;
}();

struct Targets {
    Targets(VkDevice device,const VkPhysicalDeviceMemoryProperties& memory,VkExtent2D size,VkImageView opaqueDepth)
        :size(size),sourceDepth(opaqueDepth),
         pyramid(device,memory,size,pyramidFormat,0,std::bit_width(std::max(size.width,size.height))),
         reduce(device,sourceDepth,pyramid.image,size,pyramid.range.levelCount,scene_depth_reduce_comp) {}

    VkExtent2D size;
    VkImageView sourceDepth;
    NativeComputeImage pyramid;
    VulkanDepthPyramid reduce;
    bool initialized=false;
};

NativeGraphImageUse sampled(NativeGraphImageId id,VkImageLayout layout=shaderRead,VkImageSubresourceRange range={}) {
    return {id,range,compute,VK_ACCESS_SHADER_READ_BIT,layout,NativeGraphAccess::Read};
}

NativeGraphImageUse written(NativeGraphImageId id,VkImageSubresourceRange range={}) {
    return {id,range,compute,VK_ACCESS_SHADER_WRITE_BIT,general,NativeGraphAccess::Write};
}

bool finite(const auto& values) {
    return std::all_of(values.begin(),values.end(),[](float value){return std::isfinite(value);});
}

}

struct NativeScreenLighting::Impl {
    Impl(VkPhysicalDevice physical,VkDevice device,VkFormat format)
        :device(device),format(format),memory([physical] {
            VkPhysicalDeviceMemoryProperties result{};
            vkGetPhysicalDeviceMemoryProperties(physical,&result);
            return result;
         }()),uniform{{{device,memory},{device,memory}}},dispatch(device,screenKernel(format),screenBindings,1) {
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter=info.minFilter=VK_FILTER_NEAREST;
        info.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU=info.addressModeV=info.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.maxLod=VK_LOD_CLAMP_NONE;
        info.maxAnisotropy=1.f;
        checkCompute(vkCreateSampler(device,&info,nullptr,&sampler),"create native screen lighting sampler");
    }
    ~Impl() {vkDestroySampler(device,sampler,nullptr);}

    VkDevice device;
    VkFormat format;
    VkPhysicalDeviceMemoryProperties memory;
    std::array<FrameBuffer,VoxelFrameContext::count> uniform;
    VulkanComputeDispatch dispatch;
    VkSampler sampler=VK_NULL_HANDLE;
    std::unique_ptr<Targets> targets;
    bool appended=false;
};

bool NativeScreenLighting::supports(VkPhysicalDevice physical,VkFormat hdr) {
    if(!physical||(hdr!=VK_FORMAT_R16G16B16A16_SFLOAT&&hdr!=VK_FORMAT_R32G32B32A32_SFLOAT))return false;
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical,&properties);
    constexpr uint32_t colorTargets=7;
    constexpr auto sample=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    constexpr auto storage=VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    return properties.limits.maxColorAttachments>=colorTargets&&properties.limits.maxFragmentOutputAttachments>=colorTargets&&
        supportsImageFormat(physical,hdr,sample|storage|VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT)&&
        supportsImageFormat(physical,pyramidFormat,sample|storage)&&supportsImageFormat(physical,VK_FORMAT_D32_SFLOAT,sample)&&
        supportsImageFormat(physical,auxiliaryFormat,sample|VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT);
}

NativeScreenLighting::NativeScreenLighting(VkPhysicalDevice physical,VkDevice device,VkFormat format) {
    if(!device||!supports(physical,format))throw std::invalid_argument("native screen lighting has unsupported Vulkan formats");
    impl_=std::make_unique<Impl>(physical,device,format);
}

NativeScreenLighting::~NativeScreenLighting()=default;

void NativeScreenLighting::resize(VkExtent2D extent,VkImageView opaqueDepth) {
    auto& state=*impl_;
    if(!extent.width||!extent.height) {state.targets.reset();state.appended=false;return;}
    if(!opaqueDepth)throw std::invalid_argument("native screen lighting requires a depth image view");
    if(state.targets&&state.targets->size.width==extent.width&&state.targets->size.height==extent.height&&
       state.targets->sourceDepth==opaqueDepth)return;
    state.targets=std::make_unique<Targets>(state.device,state.memory,extent,opaqueDepth);
    state.appended=false;
}

NativeGraphPassId NativeScreenLighting::append(NativeFrameGraph& graph,const NativeScreenLightingInputs& sources,
                                               NativeGraphPassId after,const NativeScreenLightingFrame& frame) {
    auto& state=*impl_;
    state.appended=false;
    if(!state.targets||sources.depthView!=state.targets->sourceDepth||!sources.colorImage||!sources.colorView||!sources.normalView||
       !sources.diffuseResponseView||!sources.indirectFallbackView||!sources.specularFallbackView)
        throw std::invalid_argument("native screen lighting requires current opaque color, depth and receiver attachments");
    if(!finite(frame.clipFromWorld)||!finite(frame.worldFromClip)||!finite(frame.eye)||!(frame.giRangeM>0.f)||
       !(frame.reflectionRangeM>0.f)||!std::isfinite(frame.giRangeM)||!std::isfinite(frame.reflectionRangeM))
        throw std::invalid_argument("invalid native screen lighting camera or ray range");
    const auto extent=state.targets->size;
    state.uniform[VoxelFrameContext::slot()].publish({frame.clipFromWorld,frame.worldFromClip,
        {frame.eye[0],frame.eye[1],frame.eye[2],frame.giRangeM},{frame.reflectionRangeM,float(uint32_t(frame.layer)),0,0},frame.sun,frame.incident});
    const auto matrixBuffer=graph.importBuffer({state.uniform[VoxelFrameContext::slot()].buffer,sizeof(FrameUniform),VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
    auto& targets=*state.targets;
    const auto pyramid=graph.importImage({targets.pyramid.image,targets.pyramid.range,
        targets.initialized?shaderRead:VK_IMAGE_LAYOUT_UNDEFINED,targets.initialized?VkPipelineStageFlags(compute):0u,
        targets.initialized?VkAccessFlags(VK_ACCESS_SHADER_READ_BIT):0u});
    const auto resolved=sources.scratch;

    for(uint32_t level=0;level<targets.pyramid.range.levelCount;++level) {
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,level,1,0,1};
        auto input=level?sampled(pyramid,general,{VK_IMAGE_ASPECT_COLOR_BIT,level-1,1,0,1}):sampled(sources.depth,depthRead);
        after=graph.addPass({"build native screen depth mip "+std::to_string(level),{input,written(pyramid,range)},
            {},{after},[reduce=&targets.reduce,level](VkCommandBuffer command) {
                reduce->bind(command);reduce->dispatch(command,level);
            },true});
    }

    const auto imageInfo=[&](VkImageView view,VkImageLayout layout=shaderRead) {
        return VkDescriptorImageInfo{state.sampler,view,layout};
    };
    const VkDescriptorImageInfo images[]{imageInfo(sources.colorView),imageInfo(sources.depthView,depthRead),
        imageInfo(targets.pyramid.view),imageInfo(sources.normalView),imageInfo(sources.diffuseResponseView),
        imageInfo(sources.indirectFallbackView),imageInfo(sources.specularFallbackView),
        {VK_NULL_HANDLE,sources.scratchView,general}};
    const VkDescriptorBufferInfo uniforms[]{ {state.uniform[VoxelFrameContext::slot()].buffer,0,sizeof(FrameUniform)} };
    state.dispatch.update(0,images,uniforms);
    const auto composite=graph.addPass({"hybrid opaque screen lighting",{sampled(sources.color),sampled(sources.depth,depthRead),
            sampled(pyramid),sampled(sources.normal),sampled(sources.diffuseResponse),sampled(sources.indirectFallback),
            sampled(sources.specularFallback),written(resolved)},
        {{matrixBuffer,0,sizeof(FrameUniform),compute,VK_ACCESS_UNIFORM_READ_BIT,NativeGraphAccess::Read}},
        {after},[dispatch=&state.dispatch,extent](VkCommandBuffer command) {
            dispatch->bind(command);dispatch->dispatch(command,0,{(extent.width+7)/8,(extent.height+7)/8,1});
        }});
    const auto published=graph.addPass({"publish native screen lighting",{
            {resolved,{},transfer,VK_ACCESS_TRANSFER_READ_BIT,transferSrc,NativeGraphAccess::Read},
            {sources.color,{},transfer,VK_ACCESS_TRANSFER_WRITE_BIT,transferDst,NativeGraphAccess::Write}},
        {},{composite},[source=sources.scratchImage,destination=sources.colorImage,extent](VkCommandBuffer commands) {
            const VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
            const VkImageCopy region{layer,{},layer,{},{extent.width,extent.height,1}};
            vkCmdCopyImage(commands,source,transferSrc,destination,transferDst,1,&region);
        }});
    state.appended=true;
    return published;
}

void NativeScreenLighting::commit() noexcept {
    if(impl_->appended)impl_->targets->initialized=true;
    impl_->appended=false;
}

}
