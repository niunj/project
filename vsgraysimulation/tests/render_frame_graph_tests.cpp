#include <vsgraysim/render/FrameGraph.h>
#include <vsgraysim/render/FrameImagePlan.h>
#include <vsgraysim/render/VulkanFrameSubmission.h>

#include <array>
#include <algorithm>
#include <bit>
#include <iostream>
#include <stdexcept>

namespace {
using namespace vsgraysim::render;
using Id=FramePassId;
using R=FrameResource;

void require(bool condition,const char* description) {
    if(!condition)throw std::runtime_error(description);
}

template<size_t N>
void rejects(const std::array<FramePass,N>& passes) {
    try {
        compileFrameSchedule(passes,uint32_t(R::Snapshot));
    } catch(const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("accepted invalid frame graph");
}

const VkImageMemoryBarrier& get(const ImageBarrierBatch& batch,VkImage handle,uint32_t mip=0) {
    const auto it=std::find_if(batch.images.begin(),batch.images.end(),[&](const auto& barrier) {
        return barrier.image==handle&&barrier.subresourceRange.baseMipLevel==mip;
    });
    require(it!=batch.images.end(),"missing image transition");
    return *it;
}

VkImage image(uint64_t id) { return std::bit_cast<VkImage>(id); }

void verifyOpaqueImagePlan() {
    const OpaqueImageBindings bindings{image(1),image(2),image(3),image(4),image(5),3};
    const auto plan=compileOpaqueImagePlans(bindings);
    const auto& firstDepth=get(plan.first.beforeExport,bindings.opaqueDepth);
    const auto& nextDepth=get(plan.subsequent.beforeExport,bindings.opaqueDepth);
    require(firstDepth.oldLayout==VK_IMAGE_LAYOUT_UNDEFINED&&
        nextDepth.oldLayout==opaqueDepthReadLayout&&(nextDepth.srcAccessMask&VK_ACCESS_SHADER_READ_BIT)&&
        nextDepth.newLayout==VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL&&
        nextDepth.subresourceRange.aspectMask==VK_IMAGE_ASPECT_DEPTH_BIT,
        "opaque depth export does not distinguish new and reused images");
    const auto& resumed=get(plan.first.afterExport,bindings.rasterDepth);
    require(resumed.newLayout==opaqueDepthReadLayout&&(resumed.dstAccessMask&VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT),
        "transparent draw cannot load its depth attachment");
    const auto& initial=get(plan.first.beforeReduction,bindings.depthPyramid);
    const auto& repeat=get(plan.subsequent.beforeReduction,bindings.depthPyramid);
    require(initial.oldLayout==VK_IMAGE_LAYOUT_UNDEFINED&&repeat.oldLayout==pyramidLayout&&
        repeat.newLayout==pyramidLayout&&repeat.subresourceRange.levelCount==bindings.pyramidMips,
        "pyramid write preparation did not cover every level");
    for(uint32_t mip=0;mip<bindings.pyramidMips;++mip) {
        const auto& publish=mip+1<bindings.pyramidMips?plan.subsequent.beforeMip[mip+1]:plan.subsequent.beforeTransparent;
        const auto& readable=get(publish,bindings.depthPyramid,mip);
        require((readable.srcAccessMask&VK_ACCESS_SHADER_WRITE_BIT)&&(readable.dstAccessMask&VK_ACCESS_SHADER_READ_BIT)&&
            (publish.targetStages&VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT)&&readable.subresourceRange.levelCount==1,
            "pyramid write was not published for later passes");
    }
    auto resized=bindings;
    resized.pyramidMips=1;
    const auto singleMip=compileOpaqueImagePlans(resized);
    require(singleMip.first.beforeMip.size()==1&&singleMip.first.beforeTransparent.images.size()==1&&
        get(singleMip.first.beforeReduction,bindings.depthPyramid).oldLayout==VK_IMAGE_LAYOUT_UNDEFINED,
        "new generation did not reset pyramid mip states");
    auto wet=bindings;
    wet.wetSurface=image(6);
    const auto reflected=compileOpaqueImagePlans(wet).first;
    require(get(reflected.beforeReflection,wet.wetSurface).dstAccessMask==VK_ACCESS_SHADER_READ_BIT&&
        get(reflected.beforeReflection,wet.rasterColor).newLayout==VK_IMAGE_LAYOUT_GENERAL&&
        get(reflected.beforeReflectionCopy,wet.rasterColor).srcAccessMask==VK_ACCESS_SHADER_WRITE_BIT&&
        get(reflected.beforeTransparent,wet.opaqueColor).newLayout==opaqueColorReadLayout,
        "wet reflection did not publish the updated opaque color before transparent sampling");
}

void verifyTemporalImagePlan() {
    const TemporalImageBindings bindings{image(1),image(2),image(3),{image(4),image(5)},image(6)};
    const auto plans=compileTemporalImagePlans(bindings);
    for(unsigned slot=0;slot<2;++slot) {
        const auto& first=plans.first[slot];
        const auto& next=plans.subsequent[slot];
        const auto written=bindings.history[slot], previous=bindings.history[1-slot];
        const auto& depth=get(first.beforeMotion,bindings.sceneDepth);
        require(depth.oldLayout==opaqueDepthReadLayout&&depth.newLayout==opaqueDepthReadLayout&&
            depth.srcAccessMask==VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT&&depth.dstAccessMask==VK_ACCESS_SHADER_READ_BIT,
            "motion must wait for composed depth");
        const auto& motion=get(next.beforeMotion,bindings.motion);
        require(get(first.beforeMotion,bindings.motion).oldLayout==VK_IMAGE_LAYOUT_UNDEFINED&&
            motion.oldLayout==temporalReadLayout&&motion.newLayout==temporalAttachmentLayout&&
            motion.srcAccessMask==VK_ACCESS_SHADER_READ_BIT,"motion image reuse must wait for resolve");
        const auto& velocity=get(next.beforeResolve,bindings.motion);
        require(velocity.oldLayout==temporalAttachmentLayout&&velocity.newLayout==temporalReadLayout&&
            velocity.srcAccessMask==VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT&&velocity.dstAccessMask==VK_ACCESS_SHADER_READ_BIT,
            "resolve must wait for the new motion vectors");
        const auto& initialRead=get(first.beforeResolve,previous);
        require(initialRead.oldLayout==VK_IMAGE_LAYOUT_UNDEFINED&&initialRead.newLayout==temporalReadLayout&&
            get(first.beforeResolve,written).oldLayout==VK_IMAGE_LAYOUT_UNDEFINED&&
            std::none_of(next.beforeResolve.images.begin(),next.beforeResolve.images.end(),
                [previous](const auto& barrier){return barrier.image==previous;}),
            "only the initial resolve should transition the history input");
        for(const auto target:{written,bindings.historyWeight}) {
            const auto& reuse=get(next.beforeResolve,target);
            const auto& publish=get(next.afterResolve,target);
            require(reuse.oldLayout==temporalReadLayout&&reuse.newLayout==temporalAttachmentLayout&&
                (next.beforeResolve.sourceStages&VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT)&&
                publish.oldLayout==temporalAttachmentLayout&&publish.newLayout==temporalReadLayout&&
                (next.afterResolve.targetStages&VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT),
                "resolve did not acquire and publish its own targets");
        }
        require(next.afterResolve.images.size()==2,"resolve published an unexpected image");
    }
}

void verifyReflectionHistoryPlan() {
    const std::array bindings{std::array{image(21),image(22)},std::array{image(23),image(24)}};
    const auto plans=compileReflectionHistoryPlans(bindings);
    for(unsigned slot=0;slot<2;++slot)
        for(unsigned current=0;current<2;++current)
            for(const auto target:bindings[current]) {
                const auto& first=get(plans.first[slot],target);
                const auto& reuse=get(plans.reuse[slot],target);
                const auto read=VK_ACCESS_SHADER_READ_BIT,write=VK_ACCESS_SHADER_WRITE_BIT;
                const bool writing=current==slot;
                require(first.oldLayout==VK_IMAGE_LAYOUT_UNDEFINED&&
                    first.newLayout==reflectionHistoryLayout&&reuse.oldLayout==reflectionHistoryLayout&&
                    reuse.newLayout==reflectionHistoryLayout&&
                    first.dstAccessMask==(writing?write:read)&&reuse.dstAccessMask==first.dstAccessMask&&
                    reuse.srcAccessMask==(writing?read:write),"reflection history did not order the ping-pong accesses");
            }
}

void verifySubmissionPacket() {
    const auto acquire=std::bit_cast<VkSemaphore>(uint64_t(31));
    const auto complete=std::bit_cast<VkSemaphore>(uint64_t(32));
    const auto dispatch=std::bit_cast<VkCommandBuffer>(uint64_t(33));
    VulkanFrameSubmission submit;
    submit.command(dispatch);
    submit.wait(acquire,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    submit.wait(acquire,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT);
    submit.signal(complete);
    submit.signal(complete);
    const auto args=submit.arguments();
    require(args.commandBufferCount==1&&args.pCommandBuffers[0]==dispatch&&args.waitSemaphoreCount==1&&
        args.pWaitSemaphores[0]==acquire&&args.pWaitDstStageMask[0]==
        (VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT)&&
        args.signalSemaphoreCount==1&&args.pSignalSemaphores[0]==complete,
        "native submission lost an ordering scope or duplicated a binary semaphore");
}

void verifyOutputImagePlans() {
    const auto target=image(7);
    const auto acquire=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    const auto window=compileOutputImagePlans(target,acquire);
    const auto offscreen=compileOutputImagePlans(target,0);
    const auto first=size_t(OutputImageState::New);
    const auto presented=size_t(OutputImageState::Presented);
    const auto drawing=size_t(OutputImageState::Attachment);
    const auto copied=size_t(OutputImageState::ReadbackSource);
    require(get(window.beforeDraw[first],target).oldLayout==VK_IMAGE_LAYOUT_UNDEFINED&&
        get(window.beforeDraw[presented],target).oldLayout==VK_IMAGE_LAYOUT_PRESENT_SRC_KHR&&
        get(window.beforeDraw[presented],target).newLayout==outputAttachmentLayout&&
        window.beforeDraw[first].sourceStages==acquire&&window.beforeDraw[presented].sourceStages==acquire,
        "swapchain image transition must wait for acquisition on first and subsequent use");
    require(get(window.beforeCopy,target).oldLayout==outputAttachmentLayout&&
        get(window.beforeCopy,target).newLayout==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL&&
        get(window.beforeCopy,target).srcAccessMask==VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        "readback must wait for the final color or resolve write");
    require(get(window.beforePresent[false],target).oldLayout==outputAttachmentLayout&&
        get(window.beforePresent[true],target).oldLayout==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL&&
        get(window.beforePresent[true],target).newLayout==VK_IMAGE_LAYOUT_PRESENT_SRC_KHR&&
        window.beforePresent[true].sourceStages==VK_PIPELINE_STAGE_TRANSFER_BIT,
        "present must release the output from the last accessing pass");
    require(get(offscreen.beforeDraw[first],target).oldLayout==VK_IMAGE_LAYOUT_UNDEFINED&&
        get(offscreen.beforeDraw[drawing],target).oldLayout==outputAttachmentLayout&&
        get(offscreen.beforeDraw[copied],target).oldLayout==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL&&
        get(offscreen.beforeDraw[copied],target).srcAccessMask==VK_ACCESS_TRANSFER_READ_BIT&&
        offscreen.beforePresent[false].images.empty()&&offscreen.beforePresent[true].images.empty(),
        "offscreen output must remember whether it was read back and skip presentation");
}

void verifyOutputAttachmentPlans() {
    constexpr auto depthAndStencil=VK_IMAGE_ASPECT_DEPTH_BIT|VK_IMAGE_ASPECT_STENCIL_BIT;
    const std::array attachments{OutputAttachmentBinding{image(8),depthAndStencil},
        OutputAttachmentBinding{image(9),VK_IMAGE_ASPECT_COLOR_BIT}};
    const auto plans=compileOutputAttachmentPlans(attachments);
    const auto& depth=get(plans.first,attachments[0].image);
    const auto& depthReuse=get(plans.reuse,attachments[0].image);
    require(depth.oldLayout==VK_IMAGE_LAYOUT_UNDEFINED&&depth.newLayout==outputDepthLayout&&
        depthReuse.oldLayout==outputDepthLayout&&depthReuse.newLayout==outputDepthLayout&&
        (depthReuse.srcAccessMask&VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT)&&
        (depthReuse.dstAccessMask&VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT)&&
        depthReuse.subresourceRange.aspectMask==depthAndStencil,
        "reused depth attachment did not wait for depth and stencil accesses");
    const auto& msaa=get(plans.reuse,attachments[1].image);
    require(get(plans.first,attachments[1].image).oldLayout==VK_IMAGE_LAYOUT_UNDEFINED&&
        msaa.oldLayout==outputAttachmentLayout&&msaa.newLayout==outputAttachmentLayout&&
        (msaa.srcAccessMask&VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT)&&
        (msaa.dstAccessMask&VK_ACCESS_COLOR_ATTACHMENT_READ_BIT),
        "reused multisample color did not wait for prior draws and resolve");
    const auto stages=VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT|
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    require(plans.reuse.sourceStages==stages&&plans.reuse.targetStages==stages&&
        compileOutputAttachmentPlans(std::span(attachments).first(1)).reuse.images.size()==1,
        "invalid output attachment scope with or without MSAA");
}

void verifyShadowImagePlan() {
    const auto atlas=image(10);
    const auto plan=compileShadowImagePlan(atlas,5);
    const auto& initialize=get(plan.initialize,atlas);
    require(initialize.oldLayout==VK_IMAGE_LAYOUT_UNDEFINED&&
        initialize.newLayout==VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL&&
        initialize.subresourceRange.layerCount==5,"shadow sampler cannot see the whole array");
    for(uint32_t layer=0;layer<5;++layer) {
        const auto& depth=plan.layers[layer];
        const auto& write=get(depth.beforeDraw,atlas);
        const auto& read=get(depth.afterDraw,atlas);
        require(write.oldLayout==initialize.newLayout&&write.newLayout==outputDepthLayout&&
            write.srcAccessMask==VK_ACCESS_SHADER_READ_BIT&&
            write.subresourceRange.baseArrayLayer==layer&&write.subresourceRange.layerCount==1&&
            read.oldLayout==outputDepthLayout&&read.newLayout==initialize.newLayout&&
            (read.srcAccessMask&VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT)&&
            read.dstAccessMask==VK_ACCESS_SHADER_READ_BIT&&read.subresourceRange.baseArrayLayer==layer&&
            read.subresourceRange.layerCount==1,"shadow layer did not wait for sampling and publish its draw");
    }
}

void verifyLightingImagePlan() {
    const std::array images{LightingImageBinding{image(11),image(12),{96,48,1},1},
        LightingImageBinding{image(13),image(14),{96,48,1},5}};
    const auto plan=compileLightingImagePlan(images,true);
    require(get(plan.firstCompute,image(11)).oldLayout==VK_IMAGE_LAYOUT_UNDEFINED&&
        get(plan.reuseCompute,image(11)).oldLayout==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL&&
        get(plan.beforeFilter,image(11)).dstAccessMask==VK_ACCESS_SHADER_READ_BIT,
        "reflection scratch did not track initialization, reuse and filtering");
    const auto& source=get(plan.beforePublish,image(13));
    const auto& target=get(plan.beforePublish,image(14));
    const auto& visible=get(plan.afterPublish,image(14));
    require(source.newLayout==VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL&&source.subresourceRange.layerCount==5&&
        target.oldLayout==VK_IMAGE_LAYOUT_GENERAL&&target.newLayout==VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL&&
        visible.newLayout==VK_IMAGE_LAYOUT_GENERAL&&visible.dstAccessMask==VK_ACCESS_SHADER_READ_BIT,
        "lighting publication did not order the whole sampled image after the copy");
    require(compileLightingImagePlan(std::span(images).first(1),false).beforeFilter.images.empty(),
        "irradiance publication scheduled a reflection filter");
}
}

int main() try {
    FrameInput snapshot;
    snapshot.snapshotRevision=23;
    snapshot.contentRevision=9;
    snapshot.simulationTick=72;
    const auto plan=makeFramePlan(snapshot,52,1,true,true);
    constexpr std::array order{Id::PrepareScene,Id::EnvironmentCompute,Id::LocalLighting,Id::ShadowDepth,
        Id::Opaque,Id::ExportOpaque,Id::DepthPyramid,Id::Transparent,
        Id::Motion,Id::TemporalResolve,Id::PrepareOutput,Id::ToneMap,Id::OutputOverlay,Id::Readback};
    require(plan.passes.size()==order.size(),"incomplete HDR plan");
    uint32_t completed=0;
    for(size_t i=0;i<order.size();++i) {
        const auto& item=plan.passes[i];
        require(item.pass.id==order[i]&&!(item.predecessors&~completed),"incorrect pass order");
        completed|=passBit(item.pass.id);
    }
    const auto pass=[](const FramePlan& frame,Id id)->const ScheduledPass& {
        const auto entry=std::find_if(frame.passes.begin(),frame.passes.end(),
            [id](const auto& entry){return entry.pass.id==id;});
        require(entry!=frame.passes.end(),"scheduled pass missing");
        return *entry;
    };
    require(pass(plan,Id::EnvironmentCompute).predecessors==passBit(Id::PrepareScene)&&
        pass(plan,Id::LocalLighting).predecessors==(passBit(Id::PrepareScene)|passBit(Id::EnvironmentCompute))&&
        pass(plan,Id::ShadowDepth).predecessors==(passBit(Id::PrepareScene)|passBit(Id::LocalLighting))&&
        (pass(plan,Id::Opaque).predecessors&passBit(Id::ShadowDepth))&&
        (pass(plan,Id::Opaque).predecessors&passBit(Id::LocalLighting)),"scene lighting dependencies are incomplete");
    require(pass(plan,Id::Transparent).predecessors==(passBit(Id::Opaque)|passBit(Id::ExportOpaque)|passBit(Id::DepthPyramid)|
        passBit(Id::ShadowDepth)|passBit(Id::LocalLighting)|passBit(Id::EnvironmentCompute)),
        "transparency does not wait for opaque, environment and lighting resources");
    require(plan.passes.back().predecessors==passBit(Id::OutputOverlay),"readback does not wait for output overlay");
    require(pass(plan,Id::PrepareOutput).predecessors==passBit(Id::TemporalResolve)&&
        (pass(plan,Id::ToneMap).predecessors&passBit(Id::PrepareOutput)),"tone mapping missed its prepared attachments");
    const auto wet=makeFramePlan(snapshot,52,1,true,true,false,true);
    const auto& reflection=pass(wet,Id::ScreenReflection);
    require((reflection.predecessors&passBit(Id::DepthPyramid))&&
        (reflection.pass.reads&uint32_t(R::PreviousReflectionHistory))&&
        (reflection.pass.writes&uint32_t(R::CurrentReflectionHistory))&&
        (pass(wet,Id::Transparent).predecessors&passBit(Id::ScreenReflection)),
        "wet reflection must consume the depth pyramid before transparency");
    snapshot.snapshotRevision=24;
    const auto present=makeFramePlan(snapshot,53,plan.historyReadSlot(),true,false);
    require(present.historyWriteSlot==0&&present.historyReadSlot()==1&&plan.historyWriteSlot==1&&plan.serial==52&&
        plan.scene.snapshotRevision==23&&plan.scene.simulationTick==72&&plan.scene.contentRevision==9&&
        !present.contains(Id::Readback),"frame plan lost snapshot identity or scheduled an unrequested copy");
    const auto direct=makeFramePlan(snapshot,1,0,false,true);
    const auto directDependencies=pass(direct,Id::DirectScene).predecessors;
    require(direct.passes.size()==8&&(directDependencies&passBit(Id::PrepareOutput))&&
        (directDependencies&passBit(Id::ShadowDepth))&&(directDependencies&passBit(Id::LocalLighting))&&
        (directDependencies&passBit(Id::EnvironmentCompute))&&
        direct.contains(Id::DirectScene)&&!direct.contains(Id::Motion)&&
        direct.contains(Id::Readback),"invalid non-HDR window/offscreen schedule");
    const auto windowCapture=makeFramePlan(snapshot,54,0,true,true,true);
    require(windowCapture.passes.back().pass.id==Id::Present&&
        windowCapture.passes.back().predecessors==passBit(Id::Readback),
        "window presentation must follow the image copy when requested");
    const auto windowDisplay=makeFramePlan(snapshot,55,1,false,false,true);
    require(windowDisplay.passes.back().pass.id==Id::Present&&
        windowDisplay.passes.back().predecessors==passBit(Id::OutputOverlay)&&!windowDisplay.contains(Id::Readback),
        "direct window presentation must follow the last color draw");

    rejects(std::array{FramePass{Id::Readback,uint32_t(R::OutputColor),uint32_t(R::HostPixels)}});
    rejects(std::array{FramePass{Id::Readback,0,uint32_t(R::HostPixels)},
                       FramePass{Id::OutputOverlay,0,uint32_t(R::HostPixels)}});
    rejects(std::array{FramePass{Id::Readback,uint32_t(R::OutputColor),uint32_t(R::HostPixels)},
                       FramePass{Id::OutputOverlay,uint32_t(R::HostPixels),uint32_t(R::OutputColor)}});
    verifyOpaqueImagePlan();
    verifyTemporalImagePlan();
    verifyReflectionHistoryPlan();
    verifySubmissionPacket();
    verifyOutputImagePlans();
    verifyOutputAttachmentPlans();
    verifyShadowImagePlan();
    verifyLightingImagePlan();
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
