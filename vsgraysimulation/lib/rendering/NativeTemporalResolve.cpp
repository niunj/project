#include "NativeTemporalResolve.h"
#include "NativeComputeResources.h"
#include "VulkanComputeDispatch.h"
#include "native_voxel_temporal16_comp.h"
#include "native_voxel_temporal32_comp.h"

#include <cmath>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>

namespace vsgraysim::render {
namespace {

constexpr VkFormat metadataFormat=VK_FORMAT_R32_UINT;
constexpr auto shaderRead=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto transfer=VK_PIPELINE_STAGE_TRANSFER_BIT;

enum class HistoryState {Empty,Produced,Sampled};

struct History {
    History(VkDevice device,const VkPhysicalDeviceMemoryProperties& properties,VkExtent2D size,VkFormat hdr)
        :color(device,properties,size,hdr,VK_IMAGE_USAGE_TRANSFER_SRC_BIT),depth(device,properties,size,metadataFormat,0),
         objectId(device,properties,size,metadataFormat,0) {}
    detail::NativeComputeImage color,depth,objectId;
    HistoryState state=HistoryState::Empty;

    bool direct=false;
    std::array<NativeGraphImageId,3> import(NativeFrameGraph& graph) const {
        constexpr auto colorRange=detail::computeColorRange;
        if(state==HistoryState::Empty)return {graph.importImage({color.image,colorRange}),
            graph.importImage({depth.image,colorRange}),graph.importImage({objectId.image,colorRange})};
        if(state==HistoryState::Sampled)return {
            graph.importImage({color.image,colorRange,shaderRead,compute|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT}),
            graph.importImage({depth.image,colorRange,shaderRead,compute,VK_ACCESS_SHADER_READ_BIT}),
            graph.importImage({objectId.image,colorRange,shaderRead,compute,VK_ACCESS_SHADER_READ_BIT})};
        // The produced color was also copied to the opaque color attachment.
        // Depth and identity had no consumer after the resolve wrote them.
        return {graph.importImage({color.image,colorRange,direct?shaderRead:VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,compute|transfer|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                                  VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_SHADER_READ_BIT}),
            graph.importImage({depth.image,colorRange,VK_IMAGE_LAYOUT_GENERAL,compute,VK_ACCESS_SHADER_WRITE_BIT}),
            graph.importImage({objectId.image,colorRange,VK_IMAGE_LAYOUT_GENERAL,compute,VK_ACCESS_SHADER_WRITE_BIT})};
    }
};

std::span<const uint32_t> kernel(VkFormat format) {
    if(format==VK_FORMAT_R16G16B16A16_SFLOAT)return native_voxel_temporal16_comp;
    return native_voxel_temporal32_comp;
}

constexpr auto bindings=[] {
    std::array<VkDescriptorSetLayoutBinding,10> result{};
    for(uint32_t index=0;index<result.size();++index)
        result[index]={index,index<7?VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    return result;
}();

struct Push {
    std::array<float,2> jitterDelta{};
    uint32_t historyValid=0,compareObjectIds=0;
    std::array<float,2> currentJitter{};
};
static_assert(sizeof(Push)==24);

NativeGraphImageUse input(NativeGraphImageId id,VkImageLayout layout=shaderRead) {
    return {id,{},compute,VK_ACCESS_SHADER_READ_BIT,layout,NativeGraphAccess::Read};
}

NativeGraphImageUse output(NativeGraphImageId id) {
    return {id,{},compute,VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_GENERAL,NativeGraphAccess::Write};
}

}

struct NativeTemporalResolve::Impl {
    struct Pending {uint32_t written;std::optional<uint32_t> sampled;};

    Impl(VkPhysicalDevice physical,VkDevice device,VkFormat format)
        :device(device),format(format),dispatch(device,kernel(format),bindings,1,sizeof(Push)) {
        vkGetPhysicalDeviceMemoryProperties(physical,&memory);
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter=info.minFilter=VK_FILTER_NEAREST;
        info.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU=info.addressModeV=info.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.maxAnisotropy=1.f;
        detail::checkCompute(vkCreateSampler(device,&info,nullptr,&sampler),"create native temporal sampler");
    }
    ~Impl() {vkDestroySampler(device,sampler,nullptr);}

    VkDevice device;
    VkFormat format;
    VkPhysicalDeviceMemoryProperties memory{};
    VulkanComputeDispatch dispatch;
    VkSampler sampler=VK_NULL_HANDLE;
    VkExtent2D extent{};
    std::array<std::unique_ptr<History>,2> slots;
    std::optional<uint32_t> latest;
    std::optional<Pending> pending;
};

bool NativeTemporalResolve::supports(VkPhysicalDevice physical,VkFormat hdrFormat) {
    constexpr auto needed=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    return physical&&(hdrFormat==VK_FORMAT_R16G16B16A16_SFLOAT||hdrFormat==VK_FORMAT_R32G32B32A32_SFLOAT)&&
        detail::supportsImageFormat(physical,hdrFormat,needed|VK_FORMAT_FEATURE_TRANSFER_SRC_BIT)&&
        detail::supportsImageFormat(physical,metadataFormat,needed);
}

NativeTemporalResolve::NativeTemporalResolve(VkPhysicalDevice physical,VkDevice device,VkFormat format) {
    if(!device||!supports(physical,format))throw std::invalid_argument("native temporal resolve has unsupported Vulkan formats");
    impl_=std::make_unique<Impl>(physical,device,format);
}

NativeTemporalResolve::~NativeTemporalResolve()=default;

void NativeTemporalResolve::resize(VkExtent2D extent) {
    auto& state=*impl_;
    if(state.extent.width==extent.width&&state.extent.height==extent.height)return;
    std::array<std::unique_ptr<History>,2> next;
    if(extent.width&&extent.height)for(auto& slot:next)
        slot=std::make_unique<History>(state.device,state.memory,extent,state.format);
    state.slots=std::move(next);
    state.extent=extent;
    reset();
}

VkImage NativeTemporalResolve::resolvedImage() const {
    return impl_->slots[impl_->latest.value()]->color.image;
}
VkImageView NativeTemporalResolve::resolvedView() const {
    return impl_->slots[impl_->latest.value()]->color.view;
}
VkImageView NativeTemporalResolve::nextColorView() const {
    const auto& s=*impl_;
    return s.slots[s.latest?1u-*s.latest:0u]->color.view;
}

NativeGraphPassId NativeTemporalResolve::append(NativeFrameGraph& graph,const NativeTemporalInputs& sources,
                                               NativeGraphPassId after,const NativeTemporalFrame& frame,NativeGraphImageId* presentation) {
    auto& state=*impl_;
    state.pending.reset();
    if(!state.slots[0]||!sources.colorImage||!sources.colorView||!sources.motionView||!sources.depthView||!sources.objectIdView)
        throw std::invalid_argument("native temporal resolve requires active color, depth, motion and identity attachments");
    const uint32_t writeSlot=state.latest?1u-*state.latest:0u;
    auto& next=*state.slots[writeSlot];
    const bool useHistory=frame.allowHistory&&state.latest.has_value();
    const auto* previous=useHistory?state.slots[*state.latest].get():nullptr;
    const Push push{{frame.currentJitterUv[0]-frame.previousJitterUv[0],frame.currentJitterUv[1]-frame.previousJitterUv[1]},
        uint32_t(useHistory),uint32_t(frame.compareObjectIds),frame.currentJitterUv};
    if(!std::isfinite(push.jitterDelta[0])||!std::isfinite(push.jitterDelta[1]))
        throw std::invalid_argument("native temporal jitter is not finite");
    // When history is invalid, use format-compatible descriptors pointing
    // at current inputs. The shader bypasses the history path and the graph
    // need not sample an uninitialized slot on the first frame.
    const auto sampled=[&](VkImageView view,VkImageLayout layout=shaderRead) {
        return VkDescriptorImageInfo{state.sampler,view,layout};
    };
    const auto storage=[](VkImageView view){return VkDescriptorImageInfo{VK_NULL_HANDLE,view,VK_IMAGE_LAYOUT_GENERAL};};
    const auto depthLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    const VkDescriptorImageInfo descriptors[]{sampled(sources.colorView),sampled(sources.motionView),
        sampled(sources.depthView,depthLayout),sampled(sources.objectIdView),sampled(previous?previous->color.view:sources.colorView),
        sampled(previous?previous->depth.view:sources.objectIdView),sampled(previous?previous->objectId.view:sources.objectIdView),
        storage(next.color.view),storage(next.depth.view),storage(next.objectId.view)};
    state.dispatch.update(0,descriptors);

    NativeGraphPass resolve{"temporal resolve of opaque HDR",{input(sources.color),input(sources.motion),
        input(sources.depth,depthLayout),input(sources.objectId)},{},{after},{}};
    if(previous)for(const auto id:previous->import(graph))resolve.images.push_back(input(id));
    const auto writeTargets=next.import(graph);
    for(const auto id:writeTargets)resolve.images.push_back(output(id));
    const auto size=state.extent;
    resolve.commands=[dispatch=&state.dispatch,push,size](VkCommandBuffer commands) {
        dispatch->bind(commands);
        dispatch->dispatch(commands,0,{(size.width+7)/8,(size.height+7)/8,1},std::as_bytes(std::span(&push,1)));
    };
    const auto resolved=graph.addPass(std::move(resolve));
    next.direct=presentation!=nullptr;
    if(presentation) {
        *presentation=writeTargets.front();
        state.pending=Impl::Pending{writeSlot,useHistory?state.latest:std::nullopt};
        return resolved;
    }
    const auto copied=graph.addPass({"publish opaque temporal color",{
            {writeTargets.front(),{},transfer,VK_ACCESS_TRANSFER_READ_BIT,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,NativeGraphAccess::Read},
            {sources.color,{},transfer,VK_ACCESS_TRANSFER_WRITE_BIT,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,NativeGraphAccess::Write}},
        {},{resolved},[source=next.color.image,destination=sources.colorImage,size](VkCommandBuffer commands) {
            const VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
            const VkImageCopy region{layer,{},layer,{},{size.width,size.height,1}};
            vkCmdCopyImage(commands,source,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,destination,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
        }});
    state.pending=Impl::Pending{writeSlot,useHistory?state.latest:std::nullopt};
    return copied;
}

void NativeTemporalResolve::commit() noexcept {
    auto& state=*impl_;
    if(!state.pending)return;
    if(state.pending->sampled)state.slots[*state.pending->sampled]->state=HistoryState::Sampled;
    state.slots[state.pending->written]->state=HistoryState::Produced;
    state.latest=state.pending->written;
    state.pending.reset();
}

void NativeTemporalResolve::reset() noexcept {
    impl_->latest.reset();
    impl_->pending.reset();
}

}
