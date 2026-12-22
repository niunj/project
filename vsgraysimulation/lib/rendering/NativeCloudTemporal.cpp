#include "NativeCloudTemporal.h"
#include "NativeComputeResources.h"
#include "VulkanComputeDispatch.h"
#include "native_voxel_cloud_temporal16_comp.h"
#include "native_voxel_cloud_temporal32_comp.h"
#include "native_voxel_cloud_transport_comp.h"
#include "native_voxel_cloud_diffusion_comp.h"
#include "native_voxel_cloud_classify_comp.h"
#include "native_voxel_cloud_integrate_comp.h"

#include <algorithm>
#include <bit>
#include <array>
#include <optional>
#include <utility>

namespace vsgraysim::render {
namespace {

constexpr auto cloudFormat=VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr auto metaFormat=VK_FORMAT_R32_SFLOAT;
constexpr auto shaderRead=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr auto depthRead=VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
constexpr auto general=VK_IMAGE_LAYOUT_GENERAL;
constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto colorStage=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
constexpr auto fragment=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
// Packed atlas shared by detailed density taps and the three light paths.
// Each noise texel contains the original hashes on two successive Z planes.
constexpr uint32_t noiseSize=128,noiseColumns=16,transportSize=40,transportSlots=64;
constexpr uint32_t fieldWidth=noiseSize*noiseColumns,noiseRows=noiseSize*noiseSize/noiseColumns;
// Columns 1600..1799 in each 2048-texel optical row store bit masks.
// One exactly representable 8-bit value covers eight adjacent X cells.
// Two 15 x 16 x 20 fields pack eight Y slices per row in columns
// 1800..2039. The 8 x 8 x 5 low-frequency bank occupies 2040..2047.
static_assert(transportSize*transportSize+transportSize*(transportSize/8)+2*15*8+8==fieldWidth);
static_assert(transportSize==2*20 && transportSize==8*5);
constexpr std::array<VkDescriptorSetLayoutBinding,2> transportBindings{{
    {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}}};
static_assert(transportSize%8==0);

struct CloudResolveControl {
    std::array<uint32_t,4> options;
    NativeCloudFlash flash;
};
static_assert(sizeof(CloudResolveControl)==128);
using Access=NativeGraphAccess;
using detail::NativeComputeImage;
using detail::checkCompute;

constexpr auto queueBindings=[] {
    std::array<VkDescriptorSetLayoutBinding,13> result{};
    result[11]={13,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    result[12]={14,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    for(uint32_t i=0;i<11;++i) {
        const auto type=(i==0||i==5||i==10)?VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
            (i==8||i==9)?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        result[i]={i,type,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    }
    return result;
}();

constexpr auto bindings=[] {
    std::array<VkDescriptorSetLayoutBinding,8> result{};
    for(uint32_t i=0;i<result.size();++i)
        result[i]={i,i<5?VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,
            1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    return result;
}();

std::span<const uint32_t> kernel(VkFormat format) {
    if(format==VK_FORMAT_R16G16B16A16_SFLOAT)return native_voxel_cloud_temporal16_comp;
    return native_voxel_cloud_temporal32_comp;
}

VkRenderPass makeTracePass(VkDevice device) {
    std::array<VkAttachmentDescription,2> images{};
    for(auto& image:images) {
        image.format=cloudFormat;
        image.samples=VK_SAMPLE_COUNT_1_BIT;
        image.loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR;
        image.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        image.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        image.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        image.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        image.finalLayout=shaderRead;
    }
    constexpr VkAttachmentReference colors[]{
        {0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},{1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount=2;
    subpass.pColorAttachments=colors;
    constexpr VkSubpassDependency dependencies[]{
        {VK_SUBPASS_EXTERNAL,0,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,colorStage,0,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,0},
        {0,VK_SUBPASS_EXTERNAL,colorStage,compute|fragment,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,0}};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount=uint32_t(images.size());
    info.pAttachments=images.data();
    info.subpassCount=1;
    info.pSubpasses=&subpass;
    info.dependencyCount=uint32_t(std::size(dependencies));
    info.pDependencies=dependencies;
    VkRenderPass pass=VK_NULL_HANDLE;
    checkCompute(vkCreateRenderPass(device,&info,nullptr,&pass),"create native cloud trace pass");
    return pass;
}

struct History {
    enum class State {Empty,Written,Sampled};
    History(VkDevice device,const VkPhysicalDeviceMemoryProperties& memory,VkExtent2D extent)
        :color(device,memory,extent,cloudFormat,0),meta(device,memory,extent,metaFormat,0) {}

    NativeGraphImage resource(const NativeComputeImage& image) const {
        if(state==State::Sampled)return {image.image,image.range,shaderRead,compute,VK_ACCESS_SHADER_READ_BIT};
        if(state==State::Written)return {image.image,image.range,general,compute,VK_ACCESS_SHADER_WRITE_BIT};
        return {image.image,image.range};
    }
    NativeComputeImage color,meta;
    State state=State::Empty;
};

uint32_t cloudGuideStride(VkExtent2D extent) {
    // The reconstruction checks current-frame curvature and opaque depth
    // before accepting a guide cell. Cap the spacing at eight display pixels.
    return std::clamp(extent.height/135u,2u,8u);
}

VkExtent2D cloudGuideExtent(VkExtent2D extent,uint32_t stride) {
    const auto size=[stride](uint32_t length){return (length-1u+stride-1u)/stride+1u;};
    return {size(extent.width),size(extent.height)};
}

struct TraceImages {
    TraceImages(VkDevice device,VkRenderPass pass,const VkPhysicalDeviceMemoryProperties& memory,VkExtent2D extent)
        :device(device),raw(device,memory,extent,cloudFormat,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT),
         motion(device,memory,extent,cloudFormat,VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) {
        const VkImageView images[]{raw.view,motion.view};
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        info.renderPass=pass;
        info.attachmentCount=uint32_t(std::size(images));
        info.pAttachments=images;
        info.width=extent.width;
        info.height=extent.height;
        info.layers=1;
        checkCompute(vkCreateFramebuffer(device,&info,nullptr,&framebuffer),"create native cloud trace target");
    }
    ~TraceImages(){vkDestroyFramebuffer(device,framebuffer,nullptr);}

    VkDevice device;
    NativeComputeImage raw,motion;
    VkFramebuffer framebuffer=VK_NULL_HANDLE;
};

// Only the trace and guide are overwritten in every invocation. Never
// alias the temporal histories, transport cache or descriptor sets.
struct CloudScratch {
    CloudScratch(VkDevice device,VkRenderPass pass,const VkPhysicalDeviceMemoryProperties& memory,VkExtent2D size)
        :extent(size),trace(device,pass,memory,size),guide(device,pass,memory,cloudGuideExtent(size,cloudGuideStride(size))) {}
    VkExtent2D extent;
    TraceImages trace,guide;
};
using ScratchPool=std::weak_ptr<CloudScratch>;

struct Targets {
    Targets(std::shared_ptr<CloudScratch> shared,VkDevice device,const VkPhysicalDeviceMemoryProperties& memory,VkExtent2D extent)
        :extent(extent),guideStride(cloudGuideStride(extent)),guideSize(cloudGuideExtent(extent,guideStride)),
         scratch(std::move(shared)),trace(scratch->trace),guide(scratch->guide),
         history{History(device,memory,extent),History(device,memory,extent)} {}
    VkExtent2D extent;
    uint32_t guideStride;
    VkExtent2D guideSize;
    std::shared_ptr<CloudScratch> scratch;
    TraceImages &trace,&guide;
    std::array<History,2> history;
};

NativeGraphImageUse sampled(NativeGraphImageId id,VkImageLayout layout=shaderRead) {
    return {id,{},compute,VK_ACCESS_SHADER_READ_BIT,layout,Access::Read};
}

NativeGraphImageUse storage(NativeGraphImageId id) {
    return {id,{},compute,VK_ACCESS_SHADER_WRITE_BIT,general,Access::Write};
}

}

struct NativeCloudTemporal::Impl {
    struct Pending {uint32_t write;std::optional<uint32_t> read;};
    Impl(VkPhysicalDevice physical,VkDevice device,VkFormat hdr)
        :device(device),dispatch(device,kernel(hdr),bindings,1,sizeof(CloudResolveControl)) {
        vkGetPhysicalDeviceMemoryProperties(physical,&memory);
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(physical,&properties);
        const auto side=properties.limits.maxImageDimension2D;
        slotLimit=side>noiseRows?(side-noiseRows)/transportSize:0;
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter=info.minFilter=VK_FILTER_NEAREST;
        info.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU=info.addressModeV=info.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        try {
            checkCompute(vkCreateSampler(device,&info,nullptr,&sampler),"create native cloud history sampler");
            if(detail::supportsImageFormat(physical,cloudFormat,VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)) {
                info.minFilter=info.magFilter=VK_FILTER_LINEAR;
                checkCompute(vkCreateSampler(device,&info,nullptr,&fieldSampler),"create cloud transport sampler");
            }
            pass=makeTracePass(device);
        } catch(...) {
            vkDestroySampler(device,fieldSampler,nullptr);
            vkDestroySampler(device,sampler,nullptr);
            throw;
        }
    }
    ~Impl(){
        targets.reset();
        vkDestroySampler(device,fieldSampler,nullptr);
        vkDestroyRenderPass(device,pass,nullptr);
        vkDestroySampler(device,sampler,nullptr);
    }

    VkDevice device;
    VkPhysicalDeviceMemoryProperties memory{};
    VulkanComputeDispatch dispatch;
    VkSampler sampler=VK_NULL_HANDLE,fieldSampler=VK_NULL_HANDLE;
    std::unique_ptr<VulkanComputeDispatch> fieldDispatch,queueDispatch;
    uint32_t integrateKernel=0,diffusionKernel=0;
    VkDescriptorBufferInfo rayQueue{},globals{};
    PublishedCloudBindings local{};
    std::unique_ptr<NativeComputeImage> field;
    std::optional<TransportKeys> completedField;
    TransportKeys fieldKey{};
    uint64_t dirtySlots=0;
    uint32_t fieldCount=0,allocatedFieldSlots=0,slotLimit=0,lowDemandFrames=0;
    bool fieldSubmitted=false;
    VkRenderPass pass=VK_NULL_HANDLE;
    std::shared_ptr<ScratchPool> pool=std::make_shared<ScratchPool>();
    std::unique_ptr<Targets> targets;
    std::optional<uint32_t> latest;
    std::optional<Pending> pending;
};

bool NativeCloudTemporal::supports(VkPhysicalDevice physical,VkFormat hdr) {
    if(!physical||(hdr!=VK_FORMAT_R16G16B16A16_SFLOAT&&hdr!=VK_FORMAT_R32G32B32A32_SFLOAT))return false;
    constexpr auto features=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    return detail::supportsImageFormat(physical,hdr,features)&&
        detail::supportsImageFormat(physical,cloudFormat,features|VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)&&
        detail::supportsImageFormat(physical,metaFormat,features);
}

NativeCloudTemporal::NativeCloudTemporal(VkPhysicalDevice physical,VkDevice device,VkFormat hdr)
    :impl_(std::make_unique<Impl>(physical,device,hdr)) {}
NativeCloudTemporal::~NativeCloudTemporal()=default;

VkRenderPass NativeCloudTemporal::tracePass() const{return impl_->pass;}
VkFramebuffer NativeCloudTemporal::traceTarget(bool guide) const{
    return (guide?impl_->targets->guide:impl_->targets->trace).framebuffer;
}
VkExtent2D NativeCloudTemporal::guideExtent() const{return impl_->targets->guideSize;}
uint32_t NativeCloudTemporal::guideStride() const{return impl_->targets->guideStride;}
std::array<VkDescriptorImageInfo,2> NativeCloudTemporal::guideTextures() const {
    const auto& guide=impl_->targets->guide;
    return {{{impl_->sampler,guide.raw.view,shaderRead},{impl_->sampler,guide.motion.view,shaderRead}}};
}
uint32_t NativeCloudTemporal::transportCapacity(uint64_t budget) const {
    const auto rows=budget/(8ull*fieldWidth);
    if(!impl_->fieldSampler||rows<=noiseRows)return 0;
    return uint32_t(std::min<uint64_t>(std::min(transportSlots,impl_->slotLimit),(rows-noiseRows)/transportSize));
}
uint64_t NativeCloudTemporal::transportBytes() const {
    return impl_->field?8ull*fieldWidth*(noiseRows+transportSize*impl_->allocatedFieldSlots):0;
}

uint32_t NativeCloudTemporal::dirtyTransportSlots() const {
    return std::popcount(impl_->dirtySlots);
}

void NativeCloudTemporal::prepareTransport(const VkDescriptorBufferInfo& frame,const TransportKeys& key) {
    auto& state=*impl_;
    const auto count=key.count;
    state.dirtySlots=0;
    state.fieldCount=count;
    state.fieldKey=key;
    // Reclaim only after sustained low demand, at the completed frame
    // boundary. Avoid rebuilding the atlas for a one-frame camera cut.
    state.lowDemandFrames=count*2<state.allocatedFieldSlots?state.lowDemandFrames+1:0;
    if(state.lowDemandFrames>=48) {
        state.field.reset();
        state.allocatedFieldSlots=state.lowDemandFrames=0;
        state.completedField.reset();
    }
    if(!count)return;
    if(!state.fieldDispatch) {
        auto dispatch=std::make_unique<VulkanComputeDispatch>(state.device,
            native_voxel_cloud_transport_comp,transportBindings,1,sizeof(uint32_t));
        state.diffusionKernel=dispatch->addKernel(native_voxel_cloud_diffusion_comp);
        state.fieldDispatch=std::move(dispatch);
    }
    if(count>state.allocatedFieldSlots) {
        state.field=std::make_unique<NativeComputeImage>(state.device,state.memory,
            VkExtent2D{fieldWidth,noiseRows+transportSize*count},cloudFormat,0);
        state.allocatedFieldSlots=count;
        state.completedField.reset();
    }
    // Compare against GPU-completed slots only. A skipped frame or an
    // abandoned command buffer must never publish unexecuted work.
    for(uint32_t i=0;i<count;++i)
        if(!state.completedField || i>=state.completedField->count ||
           key.slots[i]!=state.completedField->slots[i])
            state.dirtySlots|=uint64_t{1}<<i;
    if(!state.dirtySlots)return;
    const VkDescriptorImageInfo image{VK_NULL_HANDLE,state.field->view,general};
    state.fieldDispatch->update(0,std::span(&image,1),std::span(&frame,1));
}

void NativeCloudTemporal::prepareQueue(VkDescriptorBufferInfo globals,const PublishedCloudBindings& local,
                                       VkDescriptorBufferInfo queue) {
    auto& state=*impl_;
    state.rayQueue=queue;
    state.globals=globals;
    state.local=local;
    if(queue.buffer)buildQueuePipelines();
}

void NativeCloudTemporal::buildQueuePipelines() {
    auto& state=*impl_;
    if(state.queueDispatch)return;
    auto dispatch=std::make_unique<VulkanComputeDispatch>(state.device,native_voxel_cloud_classify_comp,queueBindings,1);
    state.integrateKernel=dispatch->addKernel(native_voxel_cloud_integrate_comp);
    state.queueDispatch=std::move(dispatch);
}

VkDescriptorImageInfo NativeCloudTemporal::transportTexture() const {
    return {impl_->fieldSampler,impl_->field->view,shaderRead};
}
bool NativeCloudTemporal::hasHistory() const{return impl_->latest.has_value();}

void NativeCloudTemporal::shareTransientPool(const NativeCloudTemporal& sibling) {
    if(impl_->device!=sibling.impl_->device||impl_->targets)
        throw std::logic_error("invalid cloud scratch pool attachment");
    impl_->pool=sibling.impl_->pool;
}

void NativeCloudTemporal::resize(VkExtent2D extent) {
    auto& state=*impl_;
    if(state.targets&&state.targets->extent.width==extent.width&&state.targets->extent.height==extent.height)return;
    if(extent.width&&extent.height) {
        auto scratch=state.pool->lock();
        if(!scratch||scratch->extent.width!=extent.width||scratch->extent.height!=extent.height) {
            scratch=std::make_shared<CloudScratch>(state.device,state.pass,state.memory,extent);
            *state.pool=scratch;
        }
        state.targets=std::make_unique<Targets>(std::move(scratch),state.device,state.memory,extent);
    } else {
        state.targets.reset();
        state.field.reset();
        state.allocatedFieldSlots=0;
        state.completedField.reset();
    }
    reset();
}

NativeGraphPassId NativeCloudTemporal::append(NativeFrameGraph& graph,const NativeCloudTemporalInputs& sources,
    NativeGraphPassId after,std::span<const NativeGraphBufferUse> draws,bool allowHistory,bool packed,uint32_t parity,
    const NativeCloudFlash& flash,bool guided,std::function<void(bool)> trace) {
    auto& state=*impl_;
    auto& targets=*state.targets;
    const auto imported=[&](const NativeComputeImage& image){return graph.importImage({image.image,image.range});};
    const auto targetUse=[](NativeGraphImageId id) -> NativeGraphImageUse {
        return {id,{},colorStage,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_IMAGE_LAYOUT_UNDEFINED,Access::Write,shaderRead};
    };
    const NativeGraphImageUse opaqueDepth{sources.depth,{},fragment,VK_ACCESS_SHADER_READ_BIT,depthRead,Access::Read};
    const auto raw=imported(targets.trace.raw),motion=imported(targets.trace.motion);
    std::vector<NativeGraphImageUse> images{opaqueDepth,targetUse(raw),targetUse(motion)};
    const bool compact=guided&&state.rayQueue.buffer;
    NativeGraphImageId fieldId,guideColorId,guideMotionId;
    if(guided) {
        std::vector<NativeGraphImageUse> pilotImages{opaqueDepth};
        if(state.fieldCount) {
            const auto id=graph.importImage(state.completedField ?
                NativeGraphImage{state.field->image,state.field->range,shaderRead,fragment|compute,VK_ACCESS_SHADER_READ_BIT} :
                NativeGraphImage{state.field->image,state.field->range});
            fieldId=id;
            if(state.dirtySlots) {
                std::vector<NativeGraphBufferUse> fieldInputs(draws.begin(),draws.end());
                for(auto& use:fieldInputs)use.stages=compute;
                after=graph.addPass({"integrate object-space cloud light transport",{storage(id)},
                    std::move(fieldInputs),{after},[dispatch=state.fieldDispatch.get(),dirty=state.dirtySlots,
                                                initializeNoise=!state.completedField](VkCommandBuffer command) {
                        dispatch->bind(command);
                        if(initializeNoise) {
                            const uint32_t noise=~0u;
                            dispatch->dispatch(command,0,{noiseSize/8,noiseSize/4,noiseSize/2},
                                std::as_bytes(std::span(&noise,1)));
                        }
                        // One dispatch per contiguous dirty run. All writes
                        // target disjoint rows of the same storage image.
                        for(uint64_t bits=dirty;bits;) {
                            const uint32_t first=std::countr_zero(bits);
                            const uint32_t count=std::countr_one(bits>>first);
                            dispatch->dispatch(command,0,{transportSize/8,transportSize/4,transportSize*count/2},
                                std::as_bytes(std::span(&first,1)));
                            bits&=(bits+(uint64_t{1}<<first));
                        }
                    }});
                // The last two passes both read the completed diffuse bank.
                // Keep the read/write dependency through the final filter
                // since all three products share one atlas.
                constexpr const char* stages[]{"seed cloud scattering","propagate cloud scattering",
                    "propagate cloud scattering","propagate cloud scattering",
                    "resolve cloud radiance moment","filter bank radiance"};
                for(uint32_t order=0;order<std::size(stages);++order) {
                    const NativeGraphImageUse rw{id,{},compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,
                                                 general,Access::ReadWrite};
                    std::vector<NativeGraphBufferUse> inputs(draws.begin(),draws.end());
                    for(auto& use:inputs)use.stages=compute;
                    after=graph.addPass({stages[order],{rw},
                        std::move(inputs),{after},[dispatch=state.fieldDispatch.get(),dirty=state.dirtySlots,
                            kernel=state.diffusionKernel,order](VkCommandBuffer command) {
                            dispatch->bind(command,kernel);
                            for(uint64_t bits=dirty;bits;) {
                                const uint32_t first=std::countr_zero(bits);
                                const uint32_t count=std::countr_one(bits>>first);
                                const uint32_t control=first|(order<<8);
                                const auto groups=order==5?VkExtent3D{4,1,count}:VkExtent3D{3,4,5*count};
                                dispatch->dispatch(command,0,groups,std::as_bytes(std::span(&control,1)));
                                bits&=bits+(uint64_t{1}<<first);
                            }
                        }});
                }
            }
            const NativeGraphImageUse lookup{id,{},fragment,VK_ACCESS_SHADER_READ_BIT,shaderRead,Access::Read};
            pilotImages.push_back(lookup);
            images.push_back(lookup);
            state.fieldSubmitted=true;
        }
        const auto colorGuide=imported(targets.guide.raw),motionGuide=imported(targets.guide.motion);
        pilotImages.push_back(targetUse(colorGuide));
        pilotImages.push_back(targetUse(motionGuide));
        guideColorId=colorGuide;
        guideMotionId=motionGuide;
        NativeGraphPass pilot{"integrate cloud guide rays",std::move(pilotImages),
            {draws.begin(),draws.end()},{after},[trace](VkCommandBuffer){trace(true);}};
        sources.local.read(pilot,fragment,true);
        after=graph.addPass(std::move(pilot));
        for(auto id:{colorGuide,motionGuide})images.push_back({id,{},fragment,VK_ACCESS_SHADER_READ_BIT,shaderRead,Access::Read});
    }
    NativeGraphPassId traced;
    if(compact) {
        const auto buffer=state.rayQueue.buffer;
        const auto list=graph.importBuffer({buffer,state.rayQueue.range,0,0,false});
        const auto width=packed?(targets.extent.width+1)/2:targets.extent.width;
        const auto height=targets.extent.height;
        const auto sampleView=[&](VkImageView view,VkImageLayout layout=shaderRead) {
            return VkDescriptorImageInfo{state.sampler,view,layout};
        };
        auto* dispatch=state.queueDispatch.get();
        const VkDescriptorImageInfo descriptors[]{sampleView(sources.depthView,depthRead),
            sampleView(targets.guide.raw.view),sampleView(targets.guide.motion.view),
            transportTexture(),state.local.density,state.local.optics,
            {VK_NULL_HANDLE,targets.trace.raw.view,general},{VK_NULL_HANDLE,targets.trace.motion.view,general}};
        dispatch->update(0,descriptors,std::array{state.globals,state.local.field,state.rayQueue,state.local.columns,state.local.scattering});
        // The first three words are VkDispatchIndirectCommand. A second
        // dimension keeps X within the Vulkan minimum even for 8K images.
        constexpr uint32_t row=65535u*64u;
        const uint32_t rows=(width*height+row-1u)/row;
        after=graph.addPass({"reset cloud ray queue",{},
            {{list,0,queueHeaderBytes,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,Access::Write}},
            {after},[buffer,rows,profile=uint32_t(sources.counters!=VK_NULL_HANDLE)](VkCommandBuffer cmd) {
                const uint32_t header[queueHeaderBytes/4]{0,rows,1,0,profile};
                vkCmdUpdateBuffer(cmd,buffer,0,sizeof(header),header);
            }});
        std::vector<NativeGraphBufferUse> inputs(draws.begin(),draws.end());
        for(auto& input:inputs)input.stages=compute;
        NativeGraphPass classify{"classify and compact cloud rays",{
            sampled(sources.depth,depthRead),sampled(guideColorId),sampled(guideMotionId),storage(raw),storage(motion)},
            inputs,{after},[dispatch,width,height](VkCommandBuffer cmd) {
                dispatch->bind(cmd);
                dispatch->dispatch(cmd,0,{(width+7)/8,(height+7)/8,1});
            }};
        classify.buffers.push_back({list,0,queueHeaderBytes,compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,Access::ReadWrite});
        classify.buffers.push_back({list,queueHeaderBytes,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write});
        after=graph.addPass(std::move(classify));
        NativeGraphPass integrate{"integrate compacted cloud rays",{
            sampled(sources.depth,depthRead),sampled(fieldId),storage(raw),storage(motion)},
            std::move(inputs),{after},[dispatch,buffer,kernel=state.integrateKernel](VkCommandBuffer cmd) {
                dispatch->bind(cmd,kernel);
                dispatch->dispatchIndirect(cmd,0,buffer);
            }};
        integrate.buffers.push_back({list,0,VK_WHOLE_SIZE,compute|VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
            VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_INDIRECT_COMMAND_READ_BIT,Access::Read});
        sources.local.read(integrate,compute,true);
        traced=graph.addPass(std::move(integrate));
        if(sources.counters) {
            const auto host=graph.importBuffer({sources.counters,queueHeaderBytes,0,0,false});
            const auto copy=graph.addPass({"sample cloud ray counters",{},{
                {list,0,queueHeaderBytes,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT,Access::Read},
                {host,0,queueHeaderBytes,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,Access::Write}},
                {traced},[buffer,dest=sources.counters](VkCommandBuffer cmd) {
                    const VkBufferCopy region{0,0,queueHeaderBytes};
                    vkCmdCopyBuffer(cmd,buffer,dest,1,&region);
                }});
            graph.addPass({"publish cloud ray counters",{},{
                {host,0,queueHeaderBytes,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT,Access::Read}},{copy},{}});
        }
    } else {
        NativeGraphPass raster{"rasterize cloud radiance and reprojection",std::move(images),
            {draws.begin(),draws.end()},{after},[trace](VkCommandBuffer){trace(false);}};
        sources.local.read(raster,fragment,true);
        traced=graph.addPass(std::move(raster));
    }
    const bool useHistory=allowHistory&&state.latest.has_value();
    const auto slot=state.latest?1u-*state.latest:0u;
    const auto* previous=useHistory?&targets.history[*state.latest]:nullptr;
    auto& next=targets.history[slot];
    const auto newColor=graph.importImage(next.resource(next.color));
    const auto newMeta=graph.importImage(next.resource(next.meta));
    const auto sample=[&](VkImageView view,VkImageLayout layout=shaderRead) {return VkDescriptorImageInfo{state.sampler,view,layout};};
    const auto write=[](VkImageView view){return VkDescriptorImageInfo{VK_NULL_HANDLE,view,general};};
    // Current raw/motion are format-compatible for the unused first-frame
    // lookups. That leaves the older slot entirely unbound until produced.
    const VkDescriptorImageInfo descriptors[]{sample(targets.trace.raw.view),sample(targets.trace.motion.view),
        sample(sources.depthView,depthRead),sample(previous?previous->color.view:targets.trace.raw.view),
        sample(previous?previous->meta.view:targets.trace.motion.view),
        write(next.color.view),write(next.meta.view),write(sources.colorView)};
    state.dispatch.update(0,descriptors);

    NativeGraphPass resolve{"resolve advected cloud history and composite HDR",{
        sampled(raw),sampled(motion),sampled(sources.depth,depthRead),storage(newColor),storage(newMeta),
        {sources.color,{},compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,general,Access::ReadWrite}},
        {},{traced},{}};
    if(previous) {
        resolve.images.push_back(sampled(graph.importImage(previous->resource(previous->color))));
        resolve.images.push_back(sampled(graph.importImage(previous->resource(previous->meta))));
    }
    const auto extent=targets.extent;
    const CloudResolveControl controls{{uint32_t(useHistory),uint32_t(packed),parity,0},flash};
    resolve.commands=[dispatch=&state.dispatch,extent,controls](VkCommandBuffer command) {
        dispatch->bind(command);
        dispatch->dispatch(command,0,{(extent.width+7)/8,(extent.height+7)/8,1},std::as_bytes(std::span(&controls,1)));
    };
    state.pending=Impl::Pending{slot,useHistory?state.latest:std::nullopt};
    return graph.addPass(std::move(resolve));
}

void NativeCloudTemporal::commit() noexcept {
    auto& state=*impl_;
    if(state.fieldSubmitted) {
        state.completedField=state.fieldKey;
        state.fieldSubmitted=false;
    }
    if(!state.pending)return;
    if(state.pending->read)state.targets->history[*state.pending->read].state=History::State::Sampled;
    state.targets->history[state.pending->write].state=History::State::Written;
    state.latest=state.pending->write;
    state.pending.reset();
}

void NativeCloudTemporal::reset() noexcept{
    impl_->latest.reset();
    impl_->pending.reset();
    impl_->fieldSubmitted=false;
}

}
