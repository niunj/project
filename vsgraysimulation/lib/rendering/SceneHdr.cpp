#include "SceneHdr.h"
#include "EarthShader.h"
#include "EarthShaderArchive.h"
#include <vsgraysim/render/FrameImagePlan.h>
#include "VulkanComputeDispatch.h"
#include "VulkanDepthPyramid.h"
#include "VulkanFullscreenPass.h"
#include "VulkanRenderScope.h"
#include "VsgRenderScope.h"
#include <vsgraysim/earth/TransparentSurfaceBinding.h>
#include <vsgraysim/render/VulkanSceneRenderer.h>
#include <vsg/all.h>
#include <vsg/core/ScratchMemory.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>

namespace vsgraysim::render {
namespace {
constexpr VkFormat radianceFormat=VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat depthFormat=VK_FORMAT_D32_SFLOAT;

// The main View overrides only stages that declare the scene-colour marker.
// Shadow, weather reflection, standalone and sensor Views retain their stages.
class LinearSceneState : public vsg::Inherit<vsg::GraphicsPipelineState,LinearSceneState> {
public:
    void apply(vsg::Context& context,VkGraphicsPipelineCreateInfo& pipeline) const override {
        if(const auto* blend=pipeline.pColorBlendState;blend&&blend->attachmentCount==1) {
            auto state=context.scratchMemory->allocate<VkPipelineColorBlendStateCreateInfo>(1);
            auto attachments=context.scratchMemory->allocate<VkPipelineColorBlendAttachmentState>(2);
            *state=*blend;
            attachments[0]=attachments[1]=*blend->pAttachments;
            state->attachmentCount=2;
            state->pAttachments=attachments;
            pipeline.pColorBlendState=state;
        }
        for(uint32_t i=0;i<pipeline.stageCount;++i){
            const auto* info=pipeline.pStages[i].pSpecializationInfo;
            if(!info||pipeline.pStages[i].stage!=VK_SHADER_STAGE_FRAGMENT_BIT)continue;
            for(uint32_t entry=0;entry<info->mapEntryCount;++entry){
                const auto& mapping=info->pMapEntries[entry];
                if(mapping.constantID!=31||mapping.size!=sizeof(uint32_t))continue;
                auto stages=context.scratchMemory->allocate<VkPipelineShaderStageCreateInfo>(pipeline.stageCount);
                std::copy_n(pipeline.pStages,pipeline.stageCount,stages);
                auto data=context.scratchMemory->allocate<uint8_t>(info->dataSize);
                std::memcpy(data,info->pData,info->dataSize);
                const uint32_t enabled=1;
                std::memcpy(data+mapping.offset,&enabled,sizeof(enabled));
                auto specialized=context.scratchMemory->allocate<VkSpecializationInfo>(1);
                *specialized=*info;
                specialized->pData=data;
                stages[i].pSpecializationInfo=specialized;
                pipeline.pStages=stages;
                return;
            }
        }
    }
};

class FrameImageBarriers : public vsg::Inherit<vsg::Command,FrameImageBarriers> {
public:
    const ImageBarrierBatch* batch=nullptr;
    void record(vsg::CommandBuffer& cmd) const override {
        batch->record(cmd);
    }
};

// Both ping-pong branches must be visited by resource collection and
// compilation. Only command recording selects one branch.
class HistoryDraw : public vsg::Inherit<vsg::Group,HistoryDraw> {
public:
    unsigned index=0;
    void traverse(vsg::RecordTraversal& visitor) const override {
        children[index]->accept(visitor);
    }
};

// Cloud reflection and density passes record before any camera view. Select
// their compiled main-viewport slot even when VSG reuses a command buffer
// whose last view was the HDR presentation quad.
class ScenePreRender : public vsg::Inherit<vsg::Group,ScenePreRender> {
public:
    uint32_t sceneViewId=0;
    void traverse(vsg::RecordTraversal& visitor) const override {
        auto& buffer=*visitor.getCommandBuffer();
        const auto previous=buffer.viewID;
        buffer.viewID=sceneViewId;
        vsg::Group::traverse(visitor);
        buffer.viewID=previous;
    }
};

class WetReflection : public vsg::Inherit<vsg::Command,WetReflection> {
public:
    vsg::ImageViews inputs;
    vsg::ref_ptr<vsg::ImageView> target;
    std::array<vsg::ImageViews,2> history;
    vsg::ref_ptr<vsg::Sampler> sampler;
    vsg::ref_ptr<vsg::DescriptorBuffer> camera;

    void traverse(vsg::Visitor& visitor) override {camera->accept(visitor);}
    void traverse(vsg::ConstVisitor& visitor) const override {camera->accept(visitor);}

    void compile(vsg::Context& context) override {
        if(compute_)return;
        camera->compile(context);
        sampler->compile(context);
        constexpr auto stage=VK_SHADER_STAGE_COMPUTE_BIT;
        constexpr auto sample=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        constexpr auto storage=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        const VkDescriptorSetLayoutBinding bindings[]{
            {0,sample,1,stage,nullptr},{1,sample,1,stage,nullptr},
            {2,sample,1,stage,nullptr},{3,sample,1,stage,nullptr},
            {4,storage,1,stage,nullptr},{5,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,stage,nullptr},
            {6,sample,1,stage,nullptr},{7,sample,1,stage,nullptr},
            {8,storage,1,stage,nullptr},{9,storage,1,stage,nullptr}};
        const auto shader=earth::earthShaderCode("scene_screen_reflection.comp");
        auto compute=std::make_unique<VulkanComputeDispatch>(*context.device,shader.words,bindings,2);
        const auto id=context.deviceID;
        const auto sampled=[&](const auto& view,VkImageLayout layout) {
            return VkDescriptorImageInfo{sampler->vk(id),view->vk(id),layout};
        };
        const auto writable=[&](const auto& view) {
            return VkDescriptorImageInfo{VK_NULL_HANDLE,view->vk(id),VK_IMAGE_LAYOUT_GENERAL};
        };
        const auto& ubo=*camera->bufferInfoList.front();
        const std::array buffer{VkDescriptorBufferInfo{ubo.buffer->vk(id),ubo.offset,ubo.range}};
        for(uint32_t slot=0;slot<2;++slot) {
            const auto& prior=history[1-slot];
            const auto& next=history[slot];
            const std::array images{sampled(inputs[0],opaqueColorReadLayout),sampled(inputs[1],opaqueDepthReadLayout),
                sampled(inputs[2],pyramidLayout),sampled(inputs[3],opaqueColorReadLayout),writable(target),
                sampled(prior[0],reflectionHistoryLayout),sampled(prior[1],reflectionHistoryLayout),
                writable(next[0]),writable(next[1])};
            compute->update(slot,images,buffer);
        }
        compute_=std::move(compute);
    }

    void record(vsg::CommandBuffer& command) const override { recordSlot(command,0); }
    void recordSlot(VkCommandBuffer command,uint32_t slot) const {
        const auto extent=target->image->extent;
        compute_->bind(command);
        compute_->dispatch(command,slot,{(extent.width+7)/8,(extent.height+7)/8,1});
    }

private:
    std::unique_ptr<VulkanComputeDispatch> compute_;
};

// Bin 0 runs after the immediate opaque traversal and before sorted effects.
// Both halves use compatible render passes so the same VSG view and pipelines
// retain their ordering, shadow descriptors and culling state.
class OpaqueSnapshot : public vsg::Inherit<vsg::Command,OpaqueSnapshot> {
public:
    SceneFrameImages images;
    vsg::ref_ptr<vsg::Framebuffer> framebuffer;
    vsg::ref_ptr<vsg::RenderPass> resume;
    std::unique_ptr<VulkanDepthPyramid> reduce;
    vsg::ref_ptr<WetReflection> reflect;
    ReflectionHistoryPlans reflectionHistoryPlans;
    unsigned reflectionSlot=0;
    bool reflectionInitialized=false;
    vsg::ref_ptr<vsg::DescriptorSet> transmissionInputs;
    vsg::ref_ptr<vsg::QueryPool> timers;
    std::array<FramePassId,2> stages{};
    bool reflectThisFrame=false;

    void bindImages(SceneFrameImages next,uint32_t deviceId,VkImage wetSurface) {
        const auto image=[&](const auto& view){return view->image->vk(deviceId);};
        const OpaqueImageBindings bindings{image(next.sceneColor),image(next.sceneDepth),image(next.opaqueColor),
            image(next.opaqueDepth),image(next.depthPyramid),next.depthPyramid->image->mipLevels};
        plans_=compileOpaqueImagePlans(bindings);
        if(wetSurface) {
            auto wetBindings=bindings;
            wetBindings.wetSurface=wetSurface;
            reflectionPlans_=compileOpaqueImagePlans(wetBindings);
        }
        images=std::move(next);
        recorded_=false;
    }

    void traverse(vsg::Visitor& visitor) override {
        if(reflect)reflect->accept(visitor);
        if(transmissionInputs)transmissionInputs->accept(visitor);
    }
    void traverse(vsg::ConstVisitor& visitor) const override {
        if(reflect)reflect->accept(visitor);
        if(transmissionInputs)transmissionInputs->accept(visitor);
    }
    void compile(vsg::Context& context) override {
        if(reflect)reflect->compile(context);
        if(transmissionInputs)transmissionInputs->compile(context);
    }
    void record(vsg::CommandBuffer& command) const override {
        const VkCommandBuffer cb=command;
        const auto& plans=reflectThisFrame?reflectionPlans_:plans_;
        const auto& plan=recorded_?plans.subsequent:plans.first;
        vkCmdEndRenderPass(cb);
        if(timers)vkCmdWriteTimestamp(cb,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,*timers,0);
        for(const auto stage:stages) {
            if(stage==FramePassId::ExportOpaque) {
                plan.beforeExport.record(cb);
                exportAttachments(command);
                plan.afterExport.record(cb);
            } else {
                plan.beforeReduction.record(cb);
                reduce->bind(cb);
                for(size_t level=0;level<plan.beforeMip.size();++level) {
                    plan.beforeMip[level].record(cb);
                    reduce->dispatch(cb,uint32_t(level));
                }
            }
        }
        if(timers)vkCmdWriteTimestamp(cb,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,*timers,1);
        if(timers)vkCmdWriteTimestamp(cb,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,*timers,6);
        if(reflectThisFrame) {
            plan.beforeReflection.record(cb);
            const auto& history=reflectionInitialized?reflectionHistoryPlans.reuse:reflectionHistoryPlans.first;
            history[reflectionSlot].record(cb);
            reflect->recordSlot(cb,reflectionSlot);
            plan.beforeReflectionCopy.record(cb);
            copyAttachment(command,*images.sceneColor,*images.opaqueColor);
        }
        plan.beforeTransparent.record(cb);
        if(timers) {
            vkCmdWriteTimestamp(cb,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,*timers,7);
            vkCmdWriteTimestamp(cb,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,*timers,8);
        }
        recorded_=true;
        beginVoxelRenderScope(cb,*resume,*framebuffer,{{0,0},images.extent});
    }

private:
    OpaqueImagePlans plans_,reflectionPlans_;
    mutable bool recorded_=false;

    void copyAttachment(vsg::CommandBuffer& command,const vsg::ImageView& source,const vsg::ImageView& target) const {
        VkImageCopy copy{};
        copy.srcSubresource=copy.dstSubresource={source.subresourceRange.aspectMask,0,0,1};
        copy.extent={images.extent.width,images.extent.height,1};
        vkCmdCopyImage(command,source.image->vk(command.deviceID),VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       target.image->vk(command.deviceID),VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
    }

    void exportAttachments(vsg::CommandBuffer& command) const {
        copyAttachment(command,*images.sceneColor,*images.opaqueColor);
        copyAttachment(command,*images.sceneDepth,*images.opaqueDepth);
    }
};

vsg::ref_ptr<vsg::ImageView> image(vsg::Device& device,VkExtent2D extent,VkFormat format,
                                  VkImageUsageFlags usage,VkImageAspectFlags aspect) {
    auto target=vsg::Image::create();
    target->imageType=VK_IMAGE_TYPE_2D;
    target->format=format;
    target->extent={extent.width,extent.height,1};
    target->mipLevels=target->arrayLayers=1;
    target->samples=VK_SAMPLE_COUNT_1_BIT;
    target->tiling=VK_IMAGE_TILING_OPTIMAL;
    target->usage=usage|VK_IMAGE_USAGE_SAMPLED_BIT;
    return vsg::createImageView(&device,target,aspect);
}

vsg::AttachmentDescription colorAttachment(VkFormat format,VkAttachmentLoadOp load,
                                            VkImageLayout initial,VkImageLayout final) {
    vsg::AttachmentDescription color{};
    color.format=format;
    color.samples=VK_SAMPLE_COUNT_1_BIT;
    color.loadOp=load;
    color.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout=initial;
    color.finalLayout=final;
    return color;
}

vsg::ref_ptr<vsg::RenderPass> sceneRenderPass(vsg::Device& device,bool resume) {
    const auto color=colorAttachment(radianceFormat,resume?VK_ATTACHMENT_LOAD_OP_LOAD:VK_ATTACHMENT_LOAD_OP_CLEAR,
        resume?opaqueColorReadLayout:VK_IMAGE_LAYOUT_UNDEFINED,opaqueColorReadLayout);
    auto depth=color;
    depth.format=depthFormat;
    depth.finalLayout=opaqueDepthReadLayout;
    if(resume)depth.initialLayout=depth.finalLayout;
    auto wet=colorAttachment(radianceFormat,resume?VK_ATTACHMENT_LOAD_OP_DONT_CARE:VK_ATTACHMENT_LOAD_OP_CLEAR,
        resume?opaqueColorReadLayout:VK_IMAGE_LAYOUT_UNDEFINED,opaqueColorReadLayout);
    if(resume)wet.storeOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
    vsg::SubpassDescription subpass;
    subpass.colorAttachments={{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},{2,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    subpass.depthStencilAttachments={{1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
    constexpr auto writes=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT|
                          VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    constexpr auto accesses=VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    constexpr auto loads=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    constexpr auto shaderReaders=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    vsg::SubpassDependency before{VK_SUBPASS_EXTERNAL,0,shaderReaders,writes,
                               VK_ACCESS_SHADER_READ_BIT,accesses|loads,0};
    vsg::SubpassDependency after{0,VK_SUBPASS_EXTERNAL,writes,shaderReaders,
                              accesses,VK_ACCESS_SHADER_READ_BIT,0};
    return vsg::RenderPass::create(&device,vsg::RenderPass::Attachments{color,depth,wet},vsg::RenderPass::Subpasses{subpass},
                                  vsg::RenderPass::Dependencies{before,after});
}

vsg::ref_ptr<vsg::RenderPass> temporalRenderPass(vsg::Device& device,bool historyWeight) {
    // The frame image plan owns the transitions into and out of this pass.
    const auto target=[](VkFormat format) {
        return colorAttachment(format,VK_ATTACHMENT_LOAD_OP_DONT_CARE,temporalAttachmentLayout,temporalAttachmentLayout);
    };
    vsg::RenderPass::Attachments attachments{target(radianceFormat)};
    vsg::SubpassDescription subpass;
    subpass.colorAttachments={{0,temporalAttachmentLayout}};
    if(historyWeight) {
        attachments.push_back(target(VK_FORMAT_R8_UNORM));
        subpass.colorAttachments.push_back({1,temporalAttachmentLayout});
    }
    return vsg::RenderPass::create(&device,attachments,vsg::RenderPass::Subpasses{subpass},
                                  vsg::RenderPass::Dependencies{});
}

class ScreenDraw : public vsg::Inherit<vsg::Command,ScreenDraw> {
public:
    ScreenDraw(std::string_view fragment,const vsg::ImageInfoList& images,vsg::vec4Array& control)
        :fragment_(fragment),inputs_(vsg::DescriptorImage::create(images,0)),
         control_(vsg::DescriptorBuffer::create(vsg::ref_ptr<vsg::Data>(&control))) {}

    void traverse(vsg::Visitor& visitor) override {inputs_->accept(visitor);control_->accept(visitor);}
    void traverse(vsg::ConstVisitor& visitor) const override {inputs_->accept(visitor);control_->accept(visitor);}
    void compile(vsg::Context& context) override {
        if(pipeline_||!context.renderPass)return;
        inputs_->compile(context);
        control_->compile(context);
        std::vector<VkDescriptorImageInfo> images;
        for(const auto& image:inputs_->imageInfoList)
            images.push_back({image->sampler->vk(context.deviceID),image->imageView->vk(context.deviceID),image->imageLayout});
        const auto& ubo=*control_->bufferInfoList.front();
        const auto vertex=earth::earthShaderCode("scene_screen.vert");
        const auto fragment=earth::earthShaderCode(fragment_);
        const auto& pass=*context.renderPass;
        pipeline_=std::make_unique<VulkanFullscreenPass>(*context.device,pass,pass.maxSamples,
            uint32_t(pass.subpasses.front().colorAttachments.size()),vertex.words,fragment.words,images,
            VkDescriptorBufferInfo{ubo.buffer->vk(context.deviceID),ubo.offset,ubo.range});
        extent_=inputs_->imageInfoList.front()->imageView->image->extent;
    }
    void record(vsg::CommandBuffer& command) const override {
        if(!pipeline_)throw std::logic_error("fullscreen pass was recorded before pipeline creation");
        pipeline_->draw(command,{extent_.width,extent_.height});
    }
private:
    std::string_view fragment_;
    vsg::ref_ptr<vsg::DescriptorImage> inputs_;
    vsg::ref_ptr<vsg::DescriptorBuffer> control_;
    VkExtent3D extent_{};
    std::unique_ptr<VulkanFullscreenPass> pipeline_;
};

std::unique_ptr<VulkanDepthPyramid> depthReduction(SceneFrameImages& images,vsg::Device& device) {
    auto depth=vsg::Image::create();
    depth->imageType=VK_IMAGE_TYPE_2D;
    depth->format=VK_FORMAT_R32_SFLOAT;
    depth->extent={images.extent.width,images.extent.height,1};
    depth->mipLevels=std::bit_width(std::max(images.extent.width,images.extent.height));
    depth->arrayLayers=1;
    depth->samples=VK_SAMPLE_COUNT_1_BIT;
    depth->tiling=VK_IMAGE_TILING_OPTIMAL;
    depth->usage=VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    images.depthPyramid=vsg::createImageView(&device,depth,VK_IMAGE_ASPECT_COLOR_BIT);
    const auto shader=earth::earthShaderCode("scene_depth_reduce.comp");
    return std::make_unique<VulkanDepthPyramid>(device,images.opaqueDepth->vk(device.deviceID),
        depth->vk(device.deviceID),images.extent,depth->mipLevels,shader.words);
}

vsg::ref_ptr<vsg::MatrixTransform> objectMotionDraw(vsg::VertexIndexDraw& source,
    const vsg::ImageInfoList& images,vsg::vec4Array& object) {
    auto shaders=vsg::ShaderSet::create(vsg::ShaderStages{earth::earthShader("scene_object_motion.vert"),
        earth::earthShader("scene_object_motion.frag")});
    shaders->addAttributeBinding("position","",0,VK_FORMAT_R32G32B32_SFLOAT,{});
    shaders->addPushConstantRange("camera","",VK_SHADER_STAGE_VERTEX_BIT,0,128);
    for(uint32_t i=0;i<images.size();++i)
        shaders->addDescriptorBinding("image"+std::to_string(i),"",0,i,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                      1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("object","",0,4,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,
                                   VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,{});
    auto pipeline=vsg::GraphicsPipelineConfigurator::create(shaders);
    pipeline->enableArray("position",VK_VERTEX_INPUT_RATE_VERTEX,12);
    for(uint32_t i=0;i<images.size();++i)pipeline->assignTexture("image"+std::to_string(i),vsg::ImageInfoList{images[i]});
    pipeline->assignDescriptor("object",vsg::ref_ptr<vsg::Data>(&object));
    for(auto& state:pipeline->pipelineStates) {
        if(auto depth=state.cast<vsg::DepthStencilState>())depth->depthTestEnable=depth->depthWriteEnable=VK_FALSE;
        if(auto raster=state.cast<vsg::RasterizationState>())raster->cullMode=VK_CULL_MODE_NONE;
    }
    shaders->variants.emplace(pipeline->shaderHints,shaders->stages);
    pipeline->init();
    auto group=vsg::StateGroup::create();
    pipeline->copyTo(group);
    // Reuse the complete draw. The buffer ranges are packed for all its
    // attributes; compiling only a subset would repack the shared buffer.
    group->addChild(vsg::ref_ptr<vsg::VertexIndexDraw>(&source));
    auto transform=vsg::MatrixTransform::create();
    transform->addChild(group);
    return transform;
}

double halton(unsigned index,unsigned base) {
    double sum=0,step=1.;
    for(;index;index/=base){step/=base;sum+=step*(index%base);}
    return sum;
}
}

struct SceneHdr::Impl {
    vsg::ref_ptr<vsg::Device> device;
    vsg::ref_ptr<vsg::Group> opaqueCommands=vsg::Group::create(), motionCommands=vsg::Group::create(),
        resolveCommands=vsg::Group::create();
    vsg::ref_ptr<vsg::View> sceneView,motionView,resolveView,presentView;
    vsg::ref_ptr<vsg::RenderGraph> scene=VsgRenderScope::create(),motion=VsgRenderScope::create(),
        resolve=VsgRenderScope::create();
    vsg::ref_ptr<vsg::RenderPass> scenePass,motionPass,resolvePass;
    vsg::ref_ptr<OpaqueSnapshot> snapshot=OpaqueSnapshot::create();
    vsg::ref_ptr<FrameImageBarriers> beforeMotion=FrameImageBarriers::create(),
        beforeResolve=FrameImageBarriers::create(), afterResolve=FrameImageBarriers::create();
    TemporalImagePlans temporalPlans;
    bool temporalSubmitted=false;
    vsg::ref_ptr<vsg::Group> objectDraws=vsg::Group::create();
    SceneFrameImages images;
    vsg::ImageInfoList motionInputs;
    struct ObjectDraw {
        vsg::ref_ptr<vsg::VertexIndexDraw> source;
        vsg::ref_ptr<vsg::MatrixTransform> transform;
        vsg::ref_ptr<vsg::vec4Array> uniform;
    };
    std::map<std::string,ObjectDraw> objectCache;
    std::map<std::string,MotionInstance> previousObjects;
    std::vector<MotionInstance> objects;
    bool authoritative=false,previousAuthoritative=false;
    uint32_t timestampBits=0;
    vsg::ref_ptr<HistoryDraw> resolveDraw=HistoryDraw::create(),presentDraw=HistoryDraw::create();
    vsg::ref_ptr<vsg::vec4Array> control=vsg::vec4Array::create(6,vsg::vec4{});
    vsg::ref_ptr<vsg::vec4Array> depthCamera=vsg::vec4Array::create(13,vsg::vec4{});
    bool wetAvailable=false;
    bool hierarchical=!std::getenv("VSGRAYSIM_REFERENCE_DEPTH_TRACE");
    bool reflectionFilter=!std::getenv("VSGRAYSIM_REFERENCE_REFLECTION_FILTER");
    bool reflectionHistory=!std::getenv("VSGRAYSIM_REFERENCE_REFLECTION_HISTORY");
    bool lastWetReflection=false,reflectionHistoryActive=false;
    vsg::dmat4 reflectionClip,lastReflectionClip;
    std::array<vsg::ref_ptr<vsg::Framebuffer>,2> history;
    VkExtent2D extent{};
    struct Frame {vsg::dmat4 view{},projection{};vsg::dvec3 eye{};double time=0;uint64_t revision=0;};
    Frame current,previous;
    unsigned historySamples=0,stillSamples=0;
    bool valid=false,active=false,taa=!std::getenv("VSGRAYSIM_REFERENCE_SCENE_TAA");
};

bool SceneHdr::supports(vsg::Device& device) {
    auto* physical=device.getPhysicalDevice();
    for(auto [format,feature]:{std::pair{radianceFormat,VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
                                                       VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT |
                                                       VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                                       VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT},
                              std::pair{depthFormat,VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                                    VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
                                                    VK_FORMAT_FEATURE_TRANSFER_DST_BIT},
                              std::pair{VK_FORMAT_R32_SFLOAT,VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_TRANSFER_SRC_BIT},
                              std::pair{VK_FORMAT_R8_UNORM,VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_TRANSFER_SRC_BIT}}){
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(*physical,format,&properties);
        const auto required=feature|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if((properties.optimalTilingFeatures&required)!=required)
            return false;
    }
    const auto family=physical->getQueueFamily(VK_QUEUE_GRAPHICS_BIT);
    return family>=0&&(physical->getQueueFamilyProperties()[size_t(family)].queueFlags&VK_QUEUE_COMPUTE_BIT);
}

SceneHdr::SceneHdr(vsg::Device& device,VkExtent2D extent,vsg::View& view)
    :state_(std::make_unique<Impl>()) {
    auto& s=*state_;
    s.device=vsg::ref_ptr<vsg::Device>(&device);
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(*device.getPhysicalDevice(),radianceFormat,&format);
    s.wetAvailable=(format.optimalTilingFeatures&VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) &&
                   !std::getenv("VSGRAYSIM_REFERENCE_SCREEN_REFLECTION");
    s.sceneView=&view;
    auto screen=[&]{
        auto camera=vsg::Camera::create(vsg::Perspective::create(),vsg::LookAt::create(),
                                        vsg::ViewportState::create(extent));
        return vsg::View::create(camera,vsg::ref_ptr<vsg::Node>{},vsg::ViewFeatures(0));
    };
    s.motionView=screen();s.resolveView=screen();s.presentView=screen();
    s.motionView->camera=view.camera;
    s.resolveView->addChild(s.resolveDraw);s.presentView->addChild(s.presentDraw);
    s.scene->addChild(s.sceneView);s.motion->addChild(s.motionView);s.resolve->addChild(s.resolveView);
    // These offscreen passes are explicitly resized with their attachments.
    // The window's resize handler owns only the swapchain presentation pass.
    s.scene->windowResizeHandler = nullptr;
    s.motion->windowResizeHandler = nullptr;
    s.resolve->windowResizeHandler = nullptr;
    s.scenePass=sceneRenderPass(*s.device,false);
    s.snapshot->resume=sceneRenderPass(*s.device,true);
    s.motionPass=temporalRenderPass(*s.device,false);
    s.resolvePass=temporalRenderPass(*s.device,true);
    const auto* physical=device.getPhysicalDevice();
    const auto family=physical->getQueueFamily(VK_QUEUE_GRAPHICS_BIT);
    s.timestampBits=physical->getQueueFamilyProperties()[size_t(family)].timestampValidBits;
    if(s.timestampBits&&std::getenv("VSGRAYSIM_BENCHMARK_FENCES")) {
        s.snapshot->timers=vsg::QueryPool::create();
        s.snapshot->timers->queryCount=10;
        s.snapshot->timers->compile(&device);
    }
    auto boundary=vsg::Layer::create(0,0.,s.snapshot);
    boundary->mask=~vsg::Mask(1); // Shadow-only views never split their pass.
    s.control->properties.dataVariance=vsg::DYNAMIC_DATA;
    s.depthCamera->properties.dataVariance=vsg::DYNAMIC_DATA;
    resize(extent);
    view.addChild(boundary);
    view.overridePipelineStates.push_back(LinearSceneState::create());
}
SceneHdr::~SceneHdr()=default;
bool SceneHdr::supportsScreenReflection() const { return state_->wetAvailable; }
vsg::ref_ptr<vsg::Node> SceneHdr::passCommands(FramePassId pass) const {
    switch(pass) {
        case FramePassId::Opaque: return state_->opaqueCommands;
        case FramePassId::Motion: return state_->motionCommands;
        case FramePassId::TemporalResolve: return state_->resolveCommands;
        case FramePassId::ToneMap: return state_->presentView;
        default: throw std::logic_error("HDR pass has no standalone VSG binding");
    }
}

void SceneHdr::bindOpaqueStages(const FramePlan& plan) {
    // VSG runs opaque and transparent draws in one view. Export and depth
    // reduction must execute at that view's bin boundary.
    using Id=FramePassId;
    const auto first=std::find_if(plan.passes.begin(),plan.passes.end(),[](const auto& pass){return pass.pass.id==Id::Opaque;});
    if(first==plan.passes.end()||plan.passes.end()-first<4||
       first[1].pass.id!=Id::ExportOpaque||first[2].pass.id!=Id::DepthPyramid||first[3].pass.id!=Id::Transparent)
        throw std::logic_error("frame schedule is incompatible with the VSG scene bin boundary");
    state_->snapshot->stages={first[1].pass.id,first[2].pass.id};
    state_->scene->setValue("render_pass",std::string(framePassName(first->pass.id)));
    state_->motion->setValue("render_pass",std::string(framePassName(Id::Motion)));
    state_->resolve->setValue("render_pass",std::string(framePassName(Id::TemporalResolve)));
}
vsg::ref_ptr<vsg::Group> SceneHdr::preRenderCommands(vsg::Group& content) const {
    auto commands=ScenePreRender::create();
    commands->sceneViewId=state_->sceneView->viewID;
    commands->addChild(vsg::ref_ptr<vsg::Group>(&content));
    return commands;
}

VkExtent2D SceneHdr::extent() const { return state_->extent; }
SceneFrameImages SceneHdr::images() const { return state_->images; }

vsg::ref_ptr<vsg::ImageView> SceneHdr::sceneRadiance() const {
    const auto& framebuffer=state_->scene->framebuffer;
    return framebuffer?framebuffer->getAttachments().front():nullptr;
}

void SceneHdr::setInstances(std::vector<MotionInstance> instances,bool authoritative) {
    state_->objects=std::move(instances);
    state_->authoritative=authoritative;
}

void SceneHdr::stageObjects(SceneFrameExecutor& viewer,const std::function<void(vsg::ref_ptr<vsg::Object>)>& retire) {
    auto& s=*state_;
    auto additions=vsg::Group::create();
    std::map<std::string,Impl::ObjectDraw> next;
    for(const auto& object:s.objects) {
        if(!object.geometry||object.geometry->arrays.empty()||!object.geometry->indices)continue;
        const auto prior=s.previousObjects.find(object.objectId);
        const auto cached=s.objectCache.find(object.objectId);
        const bool changed=s.valid&&(prior==s.previousObjects.end()||
            object.geometryRevision!=prior->second.geometryRevision||object.geometry!=prior->second.geometry||
            object.worldTransform!=prior->second.worldTransform);
        if(!object.moves&&!changed&&cached==s.objectCache.end())continue;
        if(cached!=s.objectCache.end()&&cached->second.source==object.geometry) {
            next.emplace(object.objectId,cached->second);
            continue;
        }
        auto data=vsg::vec4Array::create(5,vsg::vec4{});
        data->properties.dataVariance=vsg::DYNAMIC_DATA;
        auto transform=objectMotionDraw(*object.geometry,s.motionInputs,*data);
        additions->addChild(transform);
        next.emplace(object.objectId,Impl::ObjectDraw{object.geometry,transform,data});
    }
    if(!retire&&(!additions->children.empty()||s.objectCache.size()!=next.size()))waitForSceneDraws(viewer);
    if(!additions->children.empty()&&viewer.compileManager) {
        auto compiled=viewer.compileManager->compile(additions,[&](const vsg::Context& context){return context.viewID==s.motionView->viewID;});
        if(!compiled)throw std::runtime_error("object motion upload failed: "+compiled.message);
        viewer.publish(compiled);
    }
    if(retire) {
        auto obsolete=vsg::Group::create();
        for(const auto& [id,draw]:s.objectCache) {
            const auto replacement=next.find(id);
            if(replacement==next.end()||replacement->second.transform!=draw.transform)obsolete->addChild(draw.transform);
        }
        if(!obsolete->children.empty())retire(obsolete);
    }
    s.objectCache=std::move(next);
    s.objectDraws->children.clear();
    // Keep cached draws accessible to the compile visitor before the first frame.
    for(const auto& [id,draw]:s.objectCache)s.objectDraws->addChild(draw.transform);
}

bool SceneHdr::resize(VkExtent2D extent) {
    auto& s=*state_;
    if(!extent.width||!extent.height||(extent.width==s.extent.width&&extent.height==s.extent.height))return false;
    auto raw=image(*s.device,extent,radianceFormat,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|
        (s.wetAvailable?VK_IMAGE_USAGE_STORAGE_BIT:0),VK_IMAGE_ASPECT_COLOR_BIT);
    auto depth=image(*s.device,extent,depthFormat,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_DEPTH_BIT);
    auto motion=image(*s.device,extent,radianceFormat,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
    s.images={};s.images.extent=extent;
    s.images.sceneColor=raw;s.images.sceneDepth=depth;s.images.motion=motion;
    s.images.opaqueColor=image(*s.device,extent,radianceFormat,VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
    s.images.opaqueDepth=image(*s.device,extent,depthFormat,VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_DEPTH_BIT);
    s.images.historyWeight=image(*s.device,extent,VK_FORMAT_R8_UNORM,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
    auto wet=image(*s.device,extent,radianceFormat,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
    auto sceneTarget=vsg::Framebuffer::create(s.scenePass,vsg::ImageViews{raw,depth,wet},extent.width,extent.height,1);
    auto& history=s.images.history;
    for(auto& target:history)
        target=image(*s.device,extent,radianceFormat,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
    const auto binding=[&](const auto& view){return view->image->vk(s.device->deviceID);};
    s.temporalPlans=compileTemporalImagePlans({binding(raw),binding(depth),binding(motion),
        {binding(history[0]),binding(history[1])},binding(s.images.historyWeight)});
    s.temporalSubmitted=false;
    auto sampler=vsg::Sampler::create();
    sampler->addressModeU=sampler->addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    auto nearest=vsg::Sampler::create(*sampler);
    nearest->minFilter=nearest->magFilter=VK_FILTER_NEAREST;
    nearest->mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
    std::array<vsg::ref_ptr<vsg::Framebuffer>,2> targets;
    std::array<vsg::ref_ptr<vsg::Node>,2> resolveDraw,presentDraw;
    const auto colorInfo=[&](const auto& target){
        return vsg::ImageInfo::create(sampler,target,temporalReadLayout);
    };
    const auto depthInfo=vsg::ImageInfo::create(nearest,depth,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    const auto opaqueDepth=vsg::ImageInfo::create(nearest,s.images.opaqueDepth,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    const auto opaqueColor=colorInfo(s.images.opaqueColor);
    const auto motionInfo=vsg::ImageInfo::create(nearest,motion,temporalReadLayout);
    s.motionInputs={opaqueDepth,depthInfo,opaqueColor,colorInfo(raw)};
    auto velocityDraw=ScreenDraw::create("scene_motion.frag",s.motionInputs,*s.control);
    s.snapshot->reduce=depthReduction(s.images,*s.device);
    const auto pyramid=vsg::ImageInfo::create(nearest,s.images.depthPyramid,pyramidLayout);
    s.snapshot->transmissionInputs=earth::publishOpaqueTransmission(*s.sceneView,*opaqueColor,*opaqueDepth,*pyramid,*s.depthCamera);
    if(s.wetAvailable) {
        auto reflect=WetReflection::create();
        reflect->inputs={s.images.opaqueColor,s.images.opaqueDepth,s.images.depthPyramid,wet};
        reflect->target=raw;
        reflect->sampler=nearest;
        reflect->camera=vsg::DescriptorBuffer::create(s.depthCamera);
        std::array<std::array<VkImage,2>,2> bindings{};
        for(unsigned slot=0;slot<2;++slot) {
            for(unsigned channel=0;channel<2;++channel) {
                auto page=image(*s.device,extent,radianceFormat,VK_IMAGE_USAGE_STORAGE_BIT|
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
                bindings[slot][channel]=binding(page);
                reflect->history[slot].push_back(page);
            }
        }
        s.snapshot->reflectionHistoryPlans=compileReflectionHistoryPlans(bindings);
        s.snapshot->reflectionSlot=0;
        s.snapshot->reflectionInitialized=false;
        s.snapshot->reflect=std::move(reflect);
    }
    s.snapshot->bindImages(s.images,s.device->deviceID,s.wetAvailable?binding(wet):VK_NULL_HANDLE);
    s.snapshot->framebuffer=sceneTarget;
    s.objectCache.clear();s.objectDraws->children.clear();
    for(unsigned i=0;i<2;++i){
        targets[i]=vsg::Framebuffer::create(s.resolvePass,vsg::ImageViews{history[i],s.images.historyWeight},extent.width,extent.height,1);
        resolveDraw[i]=ScreenDraw::create("scene_temporal.frag",
            vsg::ImageInfoList{colorInfo(raw),opaqueDepth,motionInfo,colorInfo(history[1-i]),depthInfo,opaqueColor},*s.control);
        presentDraw[i]=ScreenDraw::create("scene_present.frag",vsg::ImageInfoList{colorInfo(history[i])},*s.control);
    }
    s.extent=extent;s.history=std::move(targets);
    s.scene->framebuffer=sceneTarget;s.resolve->framebuffer=s.history[0];
    s.motion->framebuffer=vsg::Framebuffer::create(s.motionPass,vsg::ImageViews{motion},extent.width,extent.height,1);
    s.motionView->children={velocityDraw,s.objectDraws};
    s.scene->clearValues.resize(3);
    s.scene->clearValues[0].color={{.10f,.11f,.13f,1.f}};
    s.scene->clearValues[1].depthStencil={0.f,0};
    s.scene->clearValues[2].color={{0.f,0.f,0.f,0.f}};
    for(auto* render:{s.scene.get(),s.motion.get(),s.resolve.get()}){
        render->renderArea={{0,0},extent};
        render->viewportState->set(0,0,extent.width,extent.height);
    }
    for(auto* view:{s.sceneView.get(),s.presentView.get(),s.motionView.get(),s.resolveView.get()}){
        if(!view->camera->viewportState)view->camera->viewportState=vsg::ViewportState::create(extent);
        else view->camera->viewportState->set(0,0,extent.width,extent.height);
        if(auto p=view->camera->projectionMatrix.cast<vsg::Perspective>())
            p->aspectRatio=double(extent.width)/extent.height;
    }
    s.resolveDraw->children.clear();s.presentDraw->children.clear();
    for(unsigned i=0;i<2;++i){
        s.resolveDraw->addChild(resolveDraw[i]);
        s.presentDraw->addChild(presentDraw[i]);
    }
    s.opaqueCommands->children={s.scene};
    s.motionCommands->children={s.beforeMotion,s.motion};
    s.resolveCommands->children={s.beforeResolve,s.resolve,s.afterResolve};
    if(const auto& timers=s.snapshot->timers) {
        auto reset=vsg::ResetQueryPool::create(timers);
        reset->queryCount=10;
        const auto stamp=[&](uint32_t slot) {
            return vsg::WriteTimestamp::create(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,timers,slot);
        };
        s.opaqueCommands->children={reset,s.scene,stamp(9)};
        s.motionCommands->children={stamp(2),s.beforeMotion,s.motion,stamp(3)};
        s.resolveCommands->children={stamp(4),s.beforeResolve,s.resolve,s.afterResolve,stamp(5)};
    }
    invalidate();
    return true;
}

vsg::ref_ptr<vsg::ProjectionMatrix> SceneHdr::prepare(const vsg::Camera& camera,const FramePlan& plan) {
    auto& s=*state_;
    const auto& input=plan.scene;
    const auto simulationTime=input.simulationTime;
    const auto revision=input.contentRevision;
    const auto materialDiagnostic=input.materialDiagnostic;
    std::sort(s.sceneView->bins.begin(),s.sceneView->bins.end(),[](const auto& a,const auto& b){return a->binNumber<b->binNumber;});
    const auto projection=camera.projectionMatrix->transform();
    const auto view=camera.viewMatrix->transform();
    const auto eye=vsg::inverse(view)*vsg::dvec3{};
    const vsg::dvec3 forward(view[0].z,view[1].z,view[2].z);
    const auto& old=s.previous.view;
    const vsg::dvec3 previousForward(old[0].z,old[1].z,old[2].z);
    const bool tracked=s.authoritative&&s.previousAuthoritative;
    const double dt=simulationTime-s.previous.time;
    const bool motionValid=s.valid&&std::isfinite(simulationTime)&&
             (tracked?(dt>=0.&&dt<=.20):dt==0.&&revision==s.previous.revision)&&vsg::length(eye-s.previous.eye)<24.&&
             vsg::dot(forward,previousForward)>.98&&
             std::abs(projection[1][1]-s.previous.projection[1][1])<.25;
    s.active=!materialDiagnostic&&s.taa&&motionValid;
    const bool reference=std::getenv("VSGRAYSIM_REFERENCE_SCENE_RESOLVE")!=nullptr;
    s.stillSamples=s.active&&dt==0.&&revision==s.previous.revision&&view==s.previous.view&&projection==s.previous.projection?
        std::min(12u,s.stillSamples+1):0u;
    vsg::dmat4 jitter;
    const bool jitterRaster=s.active&&(reference||s.stillSamples<12);
    if(jitterRaster){
        const unsigned sample=(s.historySamples%8)+1;
        jitter=vsg::translate(2.*(halton(sample,2)-.5)/s.extent.width,
                              2.*(halton(sample,3)-.5)/s.extent.height,0.);
    } else if(!s.active)s.historySamples=0;
    const auto rasterProjection=jitter*projection;
    const auto inverseProjection=vsg::inverse(rasterProjection);
    const auto nearPoint=inverseProjection*vsg::dvec4(0.,0.,1.,1.);
    s.snapshot->reflectThisFrame=plan.contains(FramePassId::ScreenReflection);
    s.reflectionHistoryActive=s.reflectionHistory&&s.snapshot->reflectThisFrame&&s.lastWetReflection&&
        motionValid&&revision==s.previous.revision&&!materialDiagnostic;
    s.reflectionClip=rasterProjection*view;
    const auto reflectionReproject=s.reflectionHistoryActive?
        s.lastReflectionClip*vsg::inverse(view)*inverseProjection:vsg::dmat4{};
    std::array<vsg::vec4,13> depthCamera;
    for(unsigned i=0;i<4;++i) {
        depthCamera[i]=vsg::vec4(rasterProjection[i]);
        depthCamera[4+i]=vsg::vec4(inverseProjection[i]);
        depthCamera[9+i]=vsg::vec4(reflectionReproject[i]);
    }
    depthCamera[8]=vsg::vec4(s.hierarchical?1.f:0.f,float(1.01*nearPoint.z/nearPoint.w),
        s.reflectionHistoryActive?1.f:0.f,s.reflectionFilter?1.f:0.f);
    if(!std::equal(depthCamera.begin(),depthCamera.end(),s.depthCamera->begin())) {
        std::copy(depthCamera.begin(),depthCamera.end(),s.depthCamera->begin());
        s.depthCamera->dirty();
    }
    // Keep history and the presented image on the fixed camera grid.
    s.current={view,reference?rasterProjection:projection,eye,simulationTime,revision};
    s.images.worldToRasterClip=rasterProjection*view;
    s.images.previousWorldToHistoryClip=s.previous.projection*s.previous.view;
    const auto currentToPrevious=motionValid?s.previous.projection*s.previous.view*
        vsg::inverse(view)*vsg::inverse(rasterProjection):vsg::dmat4{};
    for(unsigned i=0;i<4;++i)(*s.control)[i]=vsg::vec4(currentToPrevious[i]);
    (*s.control)[4]=vsg::vec4(float(s.extent.width),float(s.extent.height),s.active?1.f:0.f,
                             std::isfinite(input.exposure)?std::clamp(input.exposure,.02f,32.f):1.f);
    (*s.control)[5]=reference?vsg::vec4{}:vsg::vec4(float(jitter[3].x*.5),float(jitter[3].y*.5),0,0);
    (*s.control)[5].z=materialDiagnostic?1.f:0.f;
    (*s.control)[5].w=motionValid?1.f:0.f;
    s.control->dirty();
    s.objectDraws->children.clear();
    for(const auto& instance:s.objects) {
        const auto draw=s.objectCache.find(instance.objectId);
        if(draw==s.objectCache.end())continue;
        const auto prior=s.previousObjects.find(instance.objectId);
        const bool compatible=prior!=s.previousObjects.end()&&
            prior->second.geometryRevision==instance.geometryRevision&&prior->second.geometry==instance.geometry;
        if(compatible&&prior->second.worldTransform==instance.worldTransform)continue;
        auto& value=*draw->second.uniform;
        const auto previousClip=compatible?s.previous.projection*s.previous.view*prior->second.worldTransform:vsg::dmat4{};
        for(unsigned i=0;i<4;++i)value[i]=vsg::vec4(previousClip[i]);
        value[4]=vsg::vec4(motionValid&&compatible?1.f:0.f,0,0,0);
        value.dirty();
        draw->second.transform->matrix=instance.worldTransform;
        s.objectDraws->addChild(draw->second.transform);
    }
    const unsigned index=plan.historyWriteSlot;
    const auto& barriers=(s.temporalSubmitted?s.temporalPlans.subsequent:s.temporalPlans.first).at(index);
    s.beforeMotion->batch=&barriers.beforeMotion;
    s.beforeResolve->batch=&barriers.beforeResolve;
    s.afterResolve->batch=&barriers.afterResolve;
    s.resolveDraw->index=s.presentDraw->index=index;
    s.resolve->framebuffer=s.history[index];
    if(jitterRaster)return vsg::RelativeProjection::create(jitter,camera.projectionMatrix);
    return camera.projectionMatrix;
}
void SceneHdr::submitted() {
    auto& s=*state_;
    s.lastWetReflection=s.snapshot->reflectThisFrame;
    if(s.lastWetReflection) {
        s.images.reflectionRadiance=s.snapshot->reflect->history[s.snapshot->reflectionSlot][0];
        s.images.reflectionGeometry=s.snapshot->reflect->history[s.snapshot->reflectionSlot][1];
        s.snapshot->reflectionInitialized=true;
        s.snapshot->reflectionSlot=1-s.snapshot->reflectionSlot;
        s.lastReflectionClip=s.reflectionClip;
    } else {
        s.images.reflectionRadiance=nullptr;
        s.images.reflectionGeometry=nullptr;
    }
    s.temporalSubmitted=true;
    s.previous=s.current;
    s.previousObjects.clear();
    for(const auto& instance:s.objects)s.previousObjects.emplace(instance.objectId,instance);
    s.previousAuthoritative=s.authoritative;
    s.valid=true;
    if(s.active)++s.historySamples;
}
void SceneHdr::forgetPreviousObjects() { state_->previousObjects.clear(); }

vsg::ref_ptr<vsg::Group> SceneHdr::detachGeometry(std::span<const vsg::ref_ptr<vsg::VertexIndexDraw>> geometry) {
    auto& s=*state_;
    const auto removed=[geometry](const auto& draw){return std::find(geometry.begin(),geometry.end(),draw)!=geometry.end();};
    std::erase_if(s.objects,[&](const auto& entry){return removed(entry.geometry);});
    std::erase_if(s.previousObjects,[&](const auto& entry){return removed(entry.second.geometry);});
    auto obsolete=vsg::Group::create();
    std::erase_if(s.objectCache,[&](const auto& entry) {
        if(!removed(entry.second.source))return false;
        obsolete->addChild(entry.second.transform);
        return true;
    });
    if(obsolete->children.empty())return {};
    std::erase_if(s.objectDraws->children,[&](const auto& child){
        return std::find(obsolete->children.begin(),obsolete->children.end(),child)!=obsolete->children.end();
    });
    return obsolete;
}

void SceneHdr::invalidate() {
    state_->valid=state_->active=false;
    state_->lastWetReflection=state_->reflectionHistoryActive=false;
    state_->historySamples=0;
    state_->stillSamples=0;
}
bool SceneHdr::usesHistory() const {return state_->active;}
bool SceneHdr::usesReflectionHistory() const {return state_->reflectionHistoryActive;}
void SceneHdr::readTimings(FrameStats& stats) const {
    const auto& s=*state_;
    if(!s.snapshot->timers)return;
    std::vector<uint64_t> timestamps(10);
    if(s.snapshot->timers->getResults(timestamps,0,VK_QUERY_RESULT_64_BIT)!=VK_SUCCESS)return;
    const uint64_t mask=s.timestampBits==64?~uint64_t(0):(uint64_t(1)<<s.timestampBits)-1;
    const auto ns=s.device->getPhysicalDevice()->getProperties().limits.timestampPeriod;
    const auto elapsed=[&](size_t slot){return double((timestamps[slot+1]-timestamps[slot])&mask)*ns*1.e-6;};
    stats.opaqueExportGpuMs=elapsed(0);stats.motionGpuMs=elapsed(2);stats.temporalGpuMs=elapsed(4);
    stats.screenReflectionGpuMs=s.snapshot->reflectThisFrame?elapsed(6):0.;
    stats.transparentGpuMs=elapsed(8);
}
}
