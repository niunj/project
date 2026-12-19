#include <vsgraysim/render/FrameImagePlan.h>

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace vsgraysim::render {
namespace {
struct Access {
    VkImageLayout layout=VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags stages=VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkAccessFlags flags=0;
    bool writes=false;
};

struct ImageState {
    VkImage image;
    VkImageAspectFlags aspect;
    std::vector<Access> mips;

    void transition(ImageBarrierBatch& batch,uint32_t mip,Access after) {
        auto& before=mips.at(mip);
        if(before.layout!=after.layout||before.writes||after.writes) {
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask=before.flags;
            barrier.dstAccessMask=after.flags;
            barrier.oldLayout=before.layout;
            barrier.newLayout=after.layout;
            barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
            barrier.image=image;
            barrier.subresourceRange={aspect,mip,1,0,1};
            batch.sourceStages|=before.stages;
            batch.targetStages|=after.stages;
            if(!batch.images.empty()&&canExtend(batch.images.back(),barrier)) {
                ++batch.images.back().subresourceRange.levelCount;
            } else {
                batch.images.push_back(barrier);
            }
            before=after;
        } else {
            before.stages|=after.stages;
            before.flags|=after.flags;
        }
    }

private:
    static bool canExtend(const VkImageMemoryBarrier& a,const VkImageMemoryBarrier& b) {
        const auto& x=a.subresourceRange;
        const auto& y=b.subresourceRange;
        return a.image==b.image&&a.oldLayout==b.oldLayout&&a.newLayout==b.newLayout&&
            a.srcAccessMask==b.srcAccessMask&&a.dstAccessMask==b.dstAccessMask&&
            x.aspectMask==y.aspectMask&&x.baseArrayLayer==y.baseArrayLayer&&x.layerCount==y.layerCount&&
            x.baseMipLevel+x.levelCount==y.baseMipLevel;
    }
};

constexpr auto shaderReaders=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
constexpr Access colorStore{opaqueColorReadLayout,VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,
    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,true};
constexpr Access depthStore{opaqueDepthReadLayout,VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,
    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,true};
constexpr Access exportSource{VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT};
constexpr Access exportTarget{VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,true};
constexpr Access colorResume{opaqueColorReadLayout,VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,
    VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,true};
constexpr Access depthResume{opaqueDepthReadLayout,VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT,
    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,true};
constexpr Access colorRead{opaqueColorReadLayout,shaderReaders,VK_ACCESS_SHADER_READ_BIT};
constexpr Access depthRead{opaqueDepthReadLayout,shaderReaders,VK_ACCESS_SHADER_READ_BIT};
constexpr Access pyramidRead{pyramidLayout,shaderReaders,VK_ACCESS_SHADER_READ_BIT};
constexpr Access pyramidWrite{pyramidLayout,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,true};
constexpr Access reflectionWrite{VK_IMAGE_LAYOUT_GENERAL,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,true};
constexpr Access fragmentColor{temporalReadLayout,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT};
constexpr Access fragmentDepth{opaqueDepthReadLayout,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT};
constexpr Access temporalTarget{temporalAttachmentLayout,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,true};

struct OpaqueStates {
    ImageState rasterColor,rasterDepth,opaqueColor,opaqueDepth,pyramid,wetSurface;

    OpaqueImagePlan compile() {
        OpaqueImagePlan plan;
        // The first VSG render pass performs its own attachment transitions.
        // Import its final layouts and the writes made by that pass.
        rasterColor.mips[0]=colorStore;
        rasterDepth.mips[0]=depthStore;
        rasterColor.transition(plan.beforeExport,0,exportSource);
        rasterDepth.transition(plan.beforeExport,0,exportSource);
        opaqueColor.transition(plan.beforeExport,0,exportTarget);
        opaqueDepth.transition(plan.beforeExport,0,exportTarget);

        if(!wetSurface.image)rasterColor.transition(plan.afterExport,0,colorResume);
        rasterDepth.transition(plan.afterExport,0,depthResume);
        opaqueColor.transition(plan.afterExport,0,colorRead);
        opaqueDepth.transition(plan.afterExport,0,depthRead);

        plan.beforeMip.resize(pyramid.mips.size());
        for(uint32_t level=0;level<pyramid.mips.size();++level)
            pyramid.transition(plan.beforeReduction,level,pyramidWrite);
        for(uint32_t level=1;level<pyramid.mips.size();++level)
            pyramid.transition(plan.beforeMip[level],level-1,pyramidRead);
        // Earlier levels were published while becoming reduction inputs.
        // Make the last write visible before the transparent pass.
        auto& readers=wetSurface.image?plan.beforeReflection:plan.beforeTransparent;
        pyramid.transition(readers,uint32_t(pyramid.mips.size()-1),pyramidRead);
        if(wetSurface.image) {
            wetSurface.mips[0]=colorStore;
            wetSurface.transition(readers,0,colorRead);
            rasterColor.transition(readers,0,reflectionWrite);
            rasterColor.transition(plan.beforeReflectionCopy,0,exportSource);
            opaqueColor.transition(plan.beforeReflectionCopy,0,exportTarget);
            rasterColor.transition(plan.beforeTransparent,0,colorResume);
            opaqueColor.transition(plan.beforeTransparent,0,colorRead);
        }
        return plan;
    }
};

struct TemporalStates {
    ImageState sceneColor,sceneDepth,motion;
    std::array<ImageState,2> history;
    ImageState historyWeight;

    TemporalImagePlan compile(unsigned writeSlot) {
        TemporalImagePlan plan;
        // Transparent rendering writes the composed attachments and ends
        // in their sampled layouts. The opaque copies are already published.
        sceneColor.mips[0]=colorStore;
        sceneDepth.mips[0]=depthStore;
        sceneColor.transition(plan.beforeMotion,0,fragmentColor);
        sceneDepth.transition(plan.beforeMotion,0,fragmentDepth);
        motion.transition(plan.beforeMotion,0,temporalTarget);

        motion.transition(plan.beforeResolve,0,fragmentColor);
        history[1-writeSlot].transition(plan.beforeResolve,0,fragmentColor);
        history[writeSlot].transition(plan.beforeResolve,0,temporalTarget);
        historyWeight.transition(plan.beforeResolve,0,temporalTarget);

        history[writeSlot].transition(plan.afterResolve,0,fragmentColor);
        historyWeight.transition(plan.afterResolve,0,fragmentColor);
        return plan;
    }
};
}

void ImageBarrierBatch::record(VkCommandBuffer command) const {
    if(images.empty())return;
    vkCmdPipelineBarrier(command,sourceStages,targetStages,0,0,nullptr,0,nullptr,
        uint32_t(images.size()),images.data());
}

OpaqueImagePlans compileOpaqueImagePlans(const OpaqueImageBindings& bindings) {
    if(!bindings.rasterColor||!bindings.rasterDepth||!bindings.opaqueColor||!bindings.opaqueDepth||
       !bindings.depthPyramid||!bindings.pyramidMips)
        throw std::invalid_argument("opaque frame requires all image bindings and pyramid mips");
    if(bindings.rasterColor==bindings.opaqueColor||bindings.rasterDepth==bindings.opaqueDepth)
        throw std::invalid_argument("opaque copies require distinct images");
    OpaqueStates state{
        {bindings.rasterColor,VK_IMAGE_ASPECT_COLOR_BIT,std::vector<Access>(1)},
        {bindings.rasterDepth,VK_IMAGE_ASPECT_DEPTH_BIT,std::vector<Access>(1)},
        {bindings.opaqueColor,VK_IMAGE_ASPECT_COLOR_BIT,std::vector<Access>(1)},
        {bindings.opaqueDepth,VK_IMAGE_ASPECT_DEPTH_BIT,std::vector<Access>(1)},
        {bindings.depthPyramid,VK_IMAGE_ASPECT_COLOR_BIT,std::vector<Access>(bindings.pyramidMips)},
        {bindings.wetSurface,VK_IMAGE_ASPECT_COLOR_BIT,std::vector<Access>(1)}};
    auto first=state.compile();
    return {std::move(first),state.compile()};
}

TemporalImagePlans compileTemporalImagePlans(const TemporalImageBindings& bindings) {
    const std::array images{bindings.sceneColor,bindings.sceneDepth,bindings.motion,bindings.history[0],
        bindings.history[1],bindings.historyWeight};
    for(auto it=images.begin();it!=images.end();++it)
        if(!*it||std::find(it+1,images.end(),*it)!=images.end())
            throw std::invalid_argument("temporal frame requires distinct image bindings");
    const auto color=[](VkImage image){return ImageState{image,VK_IMAGE_ASPECT_COLOR_BIT,std::vector<Access>(1)};};
    const TemporalStates fresh{color(bindings.sceneColor),
        {bindings.sceneDepth,VK_IMAGE_ASPECT_DEPTH_BIT,std::vector<Access>(1)},color(bindings.motion),
        {color(bindings.history[0]),color(bindings.history[1])},color(bindings.historyWeight)};
    TemporalImagePlans plans;
    for(unsigned slot=0;slot<2;++slot) {
        auto states=fresh;
        plans.first[slot]=states.compile(slot);
        plans.subsequent[1-slot]=states.compile(1-slot);
    }
    return plans;
}

ReflectionHistoryPlans compileReflectionHistoryPlans(const std::array<std::array<VkImage,2>,2>& bindings) {
    const VkImage images[]{bindings[0][0],bindings[0][1],bindings[1][0],bindings[1][1]};
    for(size_t index=0;index<std::size(images);++index)
        if(!images[index]||std::find(images,images+index,images[index])!=images+index)
            throw std::invalid_argument("reflection history requires four distinct images");
    constexpr Access read{reflectionHistoryLayout,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT};
    constexpr Access write{reflectionHistoryLayout,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_ACCESS_SHADER_WRITE_BIT,true};
    ReflectionHistoryPlans plans;
    for(unsigned slot=0;slot<2;++slot) {
        for(unsigned current=0;current<2;++current) {
            const auto next=current==slot?write:read;
            const auto previous=current==slot?read:write;
            for(const auto image:bindings[current]) {
                ImageState state{image,VK_IMAGE_ASPECT_COLOR_BIT,std::vector<Access>(1)};
                state.transition(plans.first[slot],0,next);
                state.mips[0]=previous;
                state.transition(plans.reuse[slot],0,next);
            }
        }
    }
    return plans;
}

OutputImagePlans compileOutputImagePlans(VkImage image,VkPipelineStageFlags acquireStages) {
    if(!image)throw std::invalid_argument("frame output requires an image");
    constexpr Access attachment{outputAttachmentLayout,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,true};
    constexpr Access presentation{VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,0};
    OutputImagePlans plans;
    ImageState output{image,VK_IMAGE_ASPECT_COLOR_BIT,std::vector<Access>(1)};
    const auto begin=[&](OutputImageState state,Access previous) {
        output.mips[0]=previous;
        output.transition(plans.beforeDraw[size_t(state)],0,attachment);
    };
    constexpr auto newImage=VK_IMAGE_LAYOUT_UNDEFINED;
    if(acquireStages) {
        // The source scope must include the semaphore wait stage even when
        // the acquired image is new and has no previous graphics accesses.
        begin(OutputImageState::New,{newImage,acquireStages,0});
        begin(OutputImageState::Presented,{presentation.layout,acquireStages,0});
        output.transition(plans.beforePresent[false],0,presentation);
    } else {
        begin(OutputImageState::New,{});
        begin(OutputImageState::Attachment,attachment);
        begin(OutputImageState::ReadbackSource,exportSource);
    }
    output.mips[0]=attachment;
    output.transition(plans.beforeCopy,0,exportSource);
    if(acquireStages)output.transition(plans.beforePresent[true],0,presentation);
    return plans;
}

void OutputImagePlans::copyToHost(VkCommandBuffer command,VkImage source,VkBuffer target,VkExtent2D extent) const {
    beforeCopy.record(command);
    VkBufferImageCopy copy{};
    copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    copy.imageExtent={extent.width,extent.height,1};
    vkCmdCopyImageToBuffer(command,source,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,target,1,&copy);

    VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
    host.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    host.srcQueueFamilyIndex=host.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    host.buffer=target;
    host.size=VK_WHOLE_SIZE;
    vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,
        0,nullptr,1,&host,0,nullptr);
}

OutputAttachmentPlans compileOutputAttachmentPlans(std::span<const OutputAttachmentBinding> bindings) {
    constexpr Access depth{outputDepthLayout,
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,true};
    constexpr Access msaa{outputAttachmentLayout,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,true};
    OutputAttachmentPlans plan;
    for(const auto& binding:bindings) {
        if(!binding.image)throw std::invalid_argument("output attachment requires an image");
        ImageState state{binding.image,binding.aspect,std::vector<Access>(1)};
        const auto access=binding.aspect&VK_IMAGE_ASPECT_DEPTH_BIT?depth:msaa;
        state.transition(plan.first,0,access);
        state.transition(plan.reuse,0,access);
    }
    return plan;
}

ShadowImagePlan compileShadowImagePlan(VkImage image,uint32_t layers) {
    if(!image||!layers)throw std::invalid_argument("shadow image requires at least one layer");
    constexpr Access sampled{VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT};
    constexpr Access attachment{outputDepthLayout,
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,true};
    ShadowImagePlan plan;
    plan.layers.resize(layers);
    ImageState state{image,VK_IMAGE_ASPECT_DEPTH_BIT,std::vector<Access>(1)};
    state.transition(plan.initialize,0,sampled);
    plan.initialize.images.front().subresourceRange.layerCount=layers;
    for(uint32_t layer=0;layer<layers;++layer) {
        auto& entry=plan.layers[layer];
        state.transition(entry.beforeDraw,0,attachment);
        state.transition(entry.afterDraw,0,sampled);
        entry.beforeDraw.images.front().subresourceRange.baseArrayLayer=layer;
        entry.afterDraw.images.front().subresourceRange.baseArrayLayer=layer;
    }
    return plan;
}

LightingImagePlan compileLightingImagePlan(std::span<const LightingImageBinding> bindings,bool filter) {
    if(bindings.size()!=(filter?2u:1u))throw std::invalid_argument("invalid local lighting image count");
    constexpr Access computeWrite{VK_IMAGE_LAYOUT_GENERAL,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_WRITE_BIT,true};
    constexpr Access computeRead{VK_IMAGE_LAYOUT_GENERAL,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_READ_BIT};
    constexpr Access sampled{VK_IMAGE_LAYOUT_GENERAL,shaderReaders,VK_ACCESS_SHADER_READ_BIT};
    constexpr Access sampledOrUploaded{VK_IMAGE_LAYOUT_GENERAL,shaderReaders|VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT,true};
    LightingImagePlan plan;
    for(size_t i=0;i<bindings.size();++i) {
        const auto& binding=bindings[i];
        if(!binding.scratch||!binding.published||binding.scratch==binding.published||!binding.layers)
            throw std::invalid_argument("invalid local lighting image binding");
        const auto transition=[&](ImageState& state,ImageBarrierBatch& batch,Access access) {
            state.transition(batch,0,access);
            batch.images.back().subresourceRange.layerCount=binding.layers;
        };
        ImageState scratch{binding.scratch,VK_IMAGE_ASPECT_COLOR_BIT,std::vector<Access>(1)};
        transition(scratch,plan.firstCompute,computeWrite);
        scratch.mips[0]=exportSource;
        transition(scratch,plan.reuseCompute,computeWrite);
        if(filter&&i==0)transition(scratch,plan.beforeFilter,computeRead);
        // The capture image is both written and read by the filter. Publish
        // its earlier write as well as waiting for the filter's sample.
        if(filter&&i==0)scratch.mips[0]={VK_IMAGE_LAYOUT_GENERAL,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,true};
        transition(scratch,plan.beforePublish,exportSource);
        ImageState published{binding.published,VK_IMAGE_ASPECT_COLOR_BIT,{sampledOrUploaded}};
        transition(published,plan.beforePublish,exportTarget);
        transition(published,plan.afterPublish,sampled);
    }
    return plan;
}

void LightingImagePlan::publish(VkCommandBuffer command,std::span<const LightingImageBinding> bindings) const {
    beforePublish.record(command);
    for(const auto& binding:bindings) {
        VkImageCopy copy{};
        copy.srcSubresource=copy.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,binding.layers};
        copy.extent=binding.extent;
        vkCmdCopyImage(command,binding.scratch,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            binding.published,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
    }
    afterPublish.record(command);
}
}
