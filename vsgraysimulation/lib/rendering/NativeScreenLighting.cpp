#include "NativeScreenLighting.h"
#include "NativeComputeResources.h"
#include "VulkanComputeDispatch.h"
#include "VulkanDepthPyramid.h"
#include "native_voxel_screen16_comp.h"
#include "native_voxel_world_radiance_comp.h"
#include "native_voxel_world_density_comp.h"
#include "native_voxel_world_exchange_comp.h"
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
#include <vector>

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
constexpr VkFormat sectorFormat=VK_FORMAT_R32G32B32A32_UINT;
constexpr VkFormat pyramidFormat=VK_FORMAT_R32_SFLOAT;
constexpr VkFormat auxiliaryFormat=VK_FORMAT_R16G16B16A16_SFLOAT;

struct alignas(16) FrameUniform {
    NativeMatrix clipFromWorld,worldFromClip;
    std::array<float,4> eyeAndGiRange, reflectionRange, sun, incident;
    std::array<uint32_t,4> lampInfo;
    std::array<std::array<std::array<float,4>,2>,NativeVoxelView::maxPointLights> lamps;
    std::array<float,4> sky;
    std::array<float,4> worldOriginCount;
    std::array<NativeRadiancePatch,192> patches;
};
static_assert(NativeVoxelView::maxPointLights==8&&offsetof(FrameUniform,patches)==496&&
              sizeof(NativeRadiancePatch)==48&&sizeof(FrameUniform)<=16384);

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
    std::array<VkDescriptorSetLayoutBinding,17> result{};
    result[0]={0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    for(uint32_t index=1;index<8;++index)
        result[index]={index,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    result[8]={8,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    for(uint32_t index=9;index<=11;++index)
        result[index]={index,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    result[12]={12,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    result[13]={13,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    result[14]={14,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    result[15]={15,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    result[16]={16,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    return result;
}();
constexpr std::array<VkDescriptorSetLayoutBinding,2> worldBindings{{
    {0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}
}};

constexpr VkDescriptorSetLayoutBinding probeSample(uint32_t n) {
    return {n,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
}
constexpr std::array exchangeBindings{worldBindings[0],worldBindings[1],probeSample(2)};
constexpr std::array gatherBindings{worldBindings[0],worldBindings[1],probeSample(2),probeSample(3)};
struct Targets {
    // Bound the two history banks to 64 MiB even at photographic resolutions.
    static VkExtent2D bankSize(VkExtent2D size) {
        return uint64_t(size.width)*size.height<=2097152?size:VkExtent2D{1,1};
    }
    static VkExtent2D cacheSize(VkExtent2D extent) {
        auto b=bankSize(extent);
        return {(b.width+1)/2,(b.height+1)/2};
    }
    Targets(VkDevice device,const VkPhysicalDeviceMemoryProperties& memory,VkExtent2D size,VkImageView opaqueDepth)
        :size(size),sourceDepth(opaqueDepth),
         banks{{{device,memory,bankSize(size),sectorFormat,0},{device,memory,bankSize(size),sectorFormat,0}}},
         bounce{{{device,memory,cacheSize(size),auxiliaryFormat,0},{device,memory,cacheSize(size),auxiliaryFormat,0}}},
         density(device,memory,{64,32},auxiliaryFormat,0,1,64),
         exchange(device,memory,{192,1},auxiliaryFormat,0),
         world(device,memory,{32,16},auxiliaryFormat,0,1,32*6),
         pyramid(device,memory,size,pyramidFormat,0,std::bit_width(std::max(size.width,size.height))),
         reduce(device,sourceDepth,pyramid.image,size,pyramid.range.levelCount,scene_depth_reduce_comp) {}

    VkExtent2D size;
    VkImageView sourceDepth;
    std::array<NativeComputeImage,2> banks,bounce;
    enum class Use { Empty, Sampled, Written };
    std::array<Use,2> usage{};
    uint32_t next=0;
    uint64_t owner=0;
    bool valid=false;
    NativeComputeImage density,exchange,world,pyramid;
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
         }()),uniform{{{device,memory},{device,memory}}},dispatch(device,screenKernel(format),screenBindings,1),
         voxelize(device,native_voxel_world_density_comp,worldBindings,1),
         propagate(device,native_voxel_world_exchange_comp,exchangeBindings,1),
         inject(device,native_voxel_world_radiance_comp,gatherBindings,1) {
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
    VulkanComputeDispatch dispatch,voxelize,propagate,inject;
    uint32_t worldCount=0;
    VkSampler sampler=VK_NULL_HANDLE;
    std::unique_ptr<Targets> targets;
    bool appended=false,usedPrior=false,publish=false;
    uint64_t pendingOwner=0;
};

bool NativeScreenLighting::supports(VkPhysicalDevice physical,VkFormat hdr) {
    if(!physical||(hdr!=VK_FORMAT_R16G16B16A16_SFLOAT&&hdr!=VK_FORMAT_R32G32B32A32_SFLOAT))return false;
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical,&properties);
    VkImageFormatProperties volume{};
    if(vkGetPhysicalDeviceImageFormatProperties(physical,auxiliaryFormat,VK_IMAGE_TYPE_3D,
        VK_IMAGE_TILING_OPTIMAL,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,0,&volume)!=VK_SUCCESS||
        volume.maxExtent.width<64||volume.maxExtent.height<32||volume.maxExtent.depth<192)return false;
    constexpr uint32_t colorTargets=8;
    constexpr auto sample=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
    constexpr auto storage=VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    return properties.limits.maxColorAttachments>=colorTargets&&properties.limits.maxFragmentOutputAttachments>=colorTargets&&
        supportsImageFormat(physical,VK_FORMAT_R32_UINT,sample)&&
        supportsImageFormat(physical,VK_FORMAT_R32G32B32A32_SFLOAT,sample)&&
        supportsImageFormat(physical,sectorFormat,sample|storage|VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)&&
        supportsImageFormat(physical,hdr,sample|storage|VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT)&&
        supportsImageFormat(physical,pyramidFormat,sample|storage)&&supportsImageFormat(physical,VK_FORMAT_D32_SFLOAT,sample)&&
        supportsImageFormat(physical,auxiliaryFormat,sample|storage|VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT);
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
       !sources.motionView||!sources.objectIdView||!sources.diffuseResponseView||!sources.indirectFallbackView||!sources.specularFallbackView||!sources.solarView)
        throw std::invalid_argument("native screen lighting requires current opaque color, depth and receiver attachments");
    if(!finite(frame.clipFromWorld)||!finite(frame.worldFromClip)||!finite(frame.eye)||!(frame.giRangeM>0.f)||
       !(frame.reflectionRangeM>0.f)||!std::isfinite(frame.giRangeM)||!std::isfinite(frame.reflectionRangeM))
        throw std::invalid_argument("invalid native screen lighting camera or ray range");
    const auto extent=state.targets->size;
    auto& targets=*state.targets;
    const uint32_t next=targets.next,prior=1-next;
    state.publish=frame.layer==NativeVoxelLayer::Combined&&Targets::bankSize(extent).width==extent.width&&
        Targets::bankSize(extent).height==extent.height;
    state.usedPrior=state.publish&&frame.allowHistory&&targets.valid&&targets.owner==frame.viewKey;
    state.pendingOwner=frame.viewKey;
    const auto bank=[&](uint32_t index,bool radiance=false) {
        auto& image=radiance?targets.bounce[index]:targets.banks[index];
        const auto use=targets.usage[index];
        if(use==Targets::Use::Empty)return graph.importImage({image.image,image.range});
        const bool read=use==Targets::Use::Sampled;
        return graph.importImage({image.image,image.range,read?shaderRead:general,compute,
            read?VK_ACCESS_SHADER_READ_BIT:VK_ACCESS_SHADER_WRITE_BIT});
    };
    FrameUniform data{frame.clipFromWorld,frame.worldFromClip,
        {frame.eye[0],frame.eye[1],frame.eye[2],frame.giRangeM},{frame.reflectionRangeM,float(uint32_t(frame.layer)),state.publish?float(1+next):0.f,state.usedPrior?1.f:0.f},frame.sun,frame.incident,frame.lampInfo,frame.lamps,frame.sky,{},{}};
    // Snap to the world grid. Off-camera surfaces are deliberately eligible.
    for(size_t i=0;i<3;++i)data.worldOriginCount[i]=1.5f*(std::floor(frame.eye[i]/1.5f)-(i==1?8.f:16.f));
    state.worldCount=0;
    if(!frame.patches.empty()&&(frame.layer==NativeVoxelLayer::Combined||frame.layer==NativeVoxelLayer::Indirect)) {
        // A fixed capacity also bounds the cost for dense forest tiles. Rank
        // by distance to the patch envelope, not the centre of a large wall.
        std::vector<std::pair<float,size_t>> order;
        order.reserve(frame.patches.size());
        for(size_t i=0;i<frame.patches.size();++i) {
            const auto& patch=frame.patches[i];
            const auto& p=patch.centreRadius;
            if(!finite(p)||!finite(patch.axis)||!finite(patch.albedoOpacity)||p[3]<=0)continue;
            const float distance=std::hypot(p[0]-frame.eye[0],p[1]-frame.eye[1],p[2]-frame.eye[2])-p[3];
            if(distance<42.f)order.emplace_back(distance,i);
        }
        state.worldCount=uint32_t(std::min(order.size(),data.patches.size()));
        std::partial_sort(order.begin(),order.begin()+state.worldCount,order.end());
        for(size_t i=0;i<state.worldCount;++i)data.patches[i]=frame.patches[order[i].second];
    }
    data.worldOriginCount[3]=float(state.worldCount);
    state.uniform[VoxelFrameContext::slot()].publish(data);
    const auto matrixBuffer=graph.importBuffer({state.uniform[VoxelFrameContext::slot()].buffer,sizeof(FrameUniform),VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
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
    const auto world=graph.importImage({targets.world.image,targets.world.range,
        targets.initialized?shaderRead:VK_IMAGE_LAYOUT_UNDEFINED,targets.initialized?VkPipelineStageFlags(compute):0u,
        targets.initialized?VkAccessFlags(VK_ACCESS_SHADER_READ_BIT):0u});
    const VkDescriptorImageInfo images[]{imageInfo(sources.colorView),imageInfo(sources.depthView,depthRead),
        imageInfo(targets.pyramid.view),imageInfo(sources.normalView),imageInfo(sources.diffuseResponseView),
        imageInfo(sources.indirectFallbackView),imageInfo(sources.specularFallbackView),
        {VK_NULL_HANDLE,sources.scratchView,general},imageInfo(sources.motionView),imageInfo(sources.objectIdView),
        imageInfo(state.usedPrior?targets.banks[prior].view:sources.objectIdView),
        {VK_NULL_HANDLE,targets.banks[next].view,general},imageInfo(sources.solarView),
        imageInfo(state.usedPrior?targets.bounce[prior].view:sources.colorView),
        {VK_NULL_HANDLE,targets.bounce[next].view,general},imageInfo(targets.world.view)};
    const VkDescriptorBufferInfo uniforms[]{ {state.uniform[VoxelFrameContext::slot()].buffer,0,sizeof(FrameUniform)} };
    state.dispatch.update(0,images,uniforms);
    const auto localGrid=[&](const NativeComputeImage& grid){
        return graph.importImage({grid.image,grid.range,targets.initialized?shaderRead:VK_IMAGE_LAYOUT_UNDEFINED,
            targets.initialized?VkPipelineStageFlags(compute):0u,targets.initialized?VkAccessFlags(VK_ACCESS_SHADER_READ_BIT):0u});
    };
    const auto density=localGrid(targets.density),exchange=localGrid(targets.exchange);
    const VkDescriptorImageInfo voxels[]{{VK_NULL_HANDLE,targets.density.view,general}};
    const VkDescriptorImageInfo transport[]{{VK_NULL_HANDLE,targets.exchange.view,general},imageInfo(targets.density.view)};
    const VkDescriptorImageInfo storage[]{{VK_NULL_HANDLE,targets.world.view,general},imageInfo(targets.density.view),imageInfo(targets.exchange.view)};
    state.voxelize.update(0,voxels,uniforms);
    state.propagate.update(0,transport,uniforms);
    state.inject.update(0,storage,uniforms);
    const NativeGraphBufferUse frameData{matrixBuffer,0,sizeof(FrameUniform),compute,VK_ACCESS_UNIFORM_READ_BIT,NativeGraphAccess::Read};
    const auto run=[&](VulkanComputeDispatch& pass,VkExtent3D groups){
        return [dispatch=&pass,groups,enabled=state.worldCount!=0](VkCommandBuffer cmd){
            if(!enabled)return;
            dispatch->bind(cmd);
            dispatch->dispatch(cmd,0,groups);
        };
    };
    const auto volume=graph.addPass({"voxelize local optical density",{written(density)},{frameData},{},
        run(state.voxelize,{16,8,16})});
    const auto bounce=graph.addPass({"exchange offscreen radiance",{sampled(density),written(exchange)},
        {frameData},{volume},run(state.propagate,{(state.worldCount+31)/32,1,1})});
    const auto injection=graph.addPass({"integrate world radiance probes",{sampled(density),sampled(exchange),written(world)},
        {frameData},{bounce},run(state.inject,{8,4,8})});
    NativeGraphPass lighting{"hybrid opaque screen lighting",{sampled(sources.color),sampled(sources.depth,depthRead),
            sampled(pyramid),sampled(sources.normal),sampled(sources.diffuseResponse),sampled(sources.indirectFallback),
            sampled(world),sampled(sources.specularFallback),sampled(sources.solar),sampled(sources.motion),sampled(sources.objectId),written(bank(next)),written(bank(next,true)),written(resolved)},
        {{matrixBuffer,0,sizeof(FrameUniform),compute,VK_ACCESS_UNIFORM_READ_BIT,NativeGraphAccess::Read}},
        {after,injection},[dispatch=&state.dispatch,extent](VkCommandBuffer command) {
            dispatch->bind(command);dispatch->dispatch(command,0,{(extent.width+7)/8,(extent.height+7)/8,1});
        }};
    if(state.usedPrior) {
        lighting.images.push_back(sampled(bank(prior)));
        lighting.images.push_back(sampled(bank(prior,true)));
    }
    const auto composite=graph.addPass(std::move(lighting));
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

uint32_t NativeScreenLighting::worldPatchCount() const noexcept {return impl_->worldCount;}

bool NativeScreenLighting::priorBound() const noexcept {
    return impl_->appended&&impl_->usedPrior;
}

void NativeScreenLighting::invalidate() noexcept {
    if(impl_->targets)impl_->targets->valid=false;
}

void NativeScreenLighting::commit() noexcept {
    if(impl_->appended) {
        auto& t=*impl_->targets;
        t.initialized=true;
        t.usage[t.next]=Targets::Use::Written;
        if(impl_->usedPrior)t.usage[1-t.next]=Targets::Use::Sampled;
        t.next=1-t.next;
        t.valid=impl_->publish;
        t.owner=impl_->pendingOwner;
    }
    impl_->appended=false;
}

}
