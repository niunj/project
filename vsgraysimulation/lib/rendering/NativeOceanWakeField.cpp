#include "NativeOceanWakeField.h"
#include "NativeComputeResources.h"
#include "VulkanComputeDispatch.h"
#include "native_voxel_ocean_wake_comp.h"
#include "native_voxel_shallow_comp.h"
#include "native_voxel_breaker_splat_comp.h"
#include "native_voxel_breaker_density_comp.h"

#include <optional>
#include <span>
#include <stdexcept>

namespace vsgraysim::render {
namespace {

// Two side-by-side 384-square charts. The near chart resolves hull features,
// and the outer chart retains the wider, older portion of the wake.
constexpr VkExtent2D extent{768,384};
constexpr auto format=VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto fragment=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
constexpr auto readOnly=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr VkDescriptorSetLayoutBinding bindings[]{
    {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {2,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}
};
// Water, impact record and two staggered sheets (position + velocity each).
constexpr uint32_t side=320, slices=20;
constexpr VkExtent2D fieldExtent{side,6*side};
constexpr VkExtent2D atlasExtent{5*side,4*side};
constexpr auto massFormat=VK_FORMAT_R32_UINT;
struct Step {
    float dt,lag;
    int dx,dz;
    std::array<float,16> omega;
};
static_assert(sizeof(Step)==80);

VkPhysicalDeviceMemoryProperties memoryProperties(VkPhysicalDevice physical) {
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(physical,&properties);
    return properties;
}

}

struct NativeOceanWakeField::Impl {
    Impl(VkPhysicalDevice physical,VkDevice logical)
        :device(logical),image(logical,memoryProperties(physical),extent,format,0),
         dispatch(logical,native_voxel_ocean_wake_comp,bindings,1),
         solve(logical,native_voxel_shallow_comp,bindings,2,sizeof(Step)),
         splat(logical,native_voxel_breaker_splat_comp,bindings,1),
         resolve(logical,native_voxel_breaker_density_comp,bindings,1),memory(memoryProperties(physical)) {
        VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        info.magFilter=info.minFilter=VK_FILTER_LINEAR;
        info.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
        info.addressModeU=info.addressModeV=info.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        info.maxAnisotropy=1.f;
        detail::checkCompute(vkCreateSampler(device,&info,nullptr,&sampler),"create native ocean disturbance sampler");
    }
    ~Impl() {vkDestroySampler(device,sampler,nullptr);}

    VkDevice device;
    detail::NativeComputeImage image;
    VulkanComputeDispatch dispatch,solve,splat,resolve;
    VkPhysicalDeviceMemoryProperties memory;
    std::unique_ptr<detail::NativeComputeImage> mass,volume;
    // Allocate local volume images only for an active coast or waterline.
    void ensureVolume() {
        for(auto& state:fields)if(!state)state=std::make_unique<detail::NativeComputeImage>(
            device,memory,fieldExtent,format,VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        if(!mass)mass=std::make_unique<detail::NativeComputeImage>(device,memory,VkExtent2D{side,side},
            massFormat,VK_IMAGE_USAGE_TRANSFER_DST_BIT,1,slices);
        if(!volume)volume=std::make_unique<detail::NativeComputeImage>(device,memory,atlasExtent,format,0);
    }
    std::array<std::unique_ptr<detail::NativeComputeImage>,2> fields;
    water::SurfaceClock submitted{},pending{};
    water::SurfaceSteps plan{};
    bool initialized=false;
    uint32_t front=0,next=0;
    VkSampler sampler=VK_NULL_HANDLE;
    std::optional<std::array<uint64_t,2>> requested,completed;
};

bool NativeOceanWakeField::supports(VkPhysicalDevice physical) {
    constexpr auto features=VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return physical&&detail::supportsImageFormat(physical,format,features)&&
        detail::supportsImageFormat(physical,massFormat,VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|
            VK_FORMAT_FEATURE_STORAGE_IMAGE_ATOMIC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT);
}

NativeOceanWakeField::NativeOceanWakeField(VkPhysicalDevice physical,VkDevice device) {
    if(!device||!supports(physical))throw std::invalid_argument("native ocean field requires linear HDR storage");
    impl_=std::make_unique<Impl>(physical,device);
}

NativeOceanWakeField::~NativeOceanWakeField()=default;

void NativeOceanWakeField::prepare(const VkDescriptorBufferInfo& frame,std::array<uint64_t,2> key,
                                   const water::SurfaceClock& clock) {
    auto& f=*impl_;
    f.requested=key;
    f.pending=clock;
    f.plan=water::planSurface(f.submitted,clock);
    f.next=f.front^(stepCount()&1u);
    if(!dirty())return;
    if(!frame.buffer||!frame.range)throw std::invalid_argument("native ocean disturbance requires the scene frame buffer");
    auto storage=[](VkImageView v){return VkDescriptorImageInfo{VK_NULL_HANDLE,v,VK_IMAGE_LAYOUT_GENERAL};};
    if(clock.active)f.ensureVolume();
    if(clock.active)for(unsigned i=0;i<2;i++) {
        const std::array states{storage(f.fields[i]->view),storage(f.fields[1-i]->view)};
        f.solve.update(i,states,std::span(&frame,1));
    }
    if(clock.active) {
        const std::array particles{storage(f.fields[f.next]->view),storage(f.mass->view)};
        const std::array density{storage(f.mass->view),storage(f.volume->view)};
        f.splat.update(0,particles,std::span(&frame,1));
        f.resolve.update(0,density,std::span(&frame,1));
    }
    // The inactive branch never reads the second image.
    const std::array images{storage(f.image.view),storage(clock.active?f.fields[f.next]->view:f.image.view)};
    f.dispatch.update(0,images,std::span(&frame,1));
}
uint32_t NativeOceanWakeField::stepCount() const noexcept {return impl_->plan.steps+uint32_t(impl_->plan.reset);}
bool NativeOceanWakeField::dirty() const noexcept {return stepCount()||impl_->requested!=impl_->completed;}
void NativeOceanWakeField::invalidate() noexcept {impl_->submitted.active=false;impl_->completed.reset();}
NativeGraphImage NativeOceanWakeField::resource() const {
    return {impl_->image.image,impl_->image.range,impl_->completed?readOnly:VK_IMAGE_LAYOUT_UNDEFINED,
        impl_->completed?VkPipelineStageFlags(fragment|compute):0u,impl_->completed?VkAccessFlags(VK_ACCESS_SHADER_READ_BIT):0u};
}
VkDescriptorImageInfo NativeOceanWakeField::sampled() const {return {impl_->sampler,impl_->image.view,readOnly};}
VkDescriptorImageInfo NativeOceanWakeField::breakers() const {
    return {impl_->sampler,impl_->fields[impl_->next]->view,VK_IMAGE_LAYOUT_GENERAL};
}
VkDescriptorImageInfo NativeOceanWakeField::rollerVolume() const {
    return {impl_->sampler,impl_->volume->view,VK_IMAGE_LAYOUT_GENERAL};
}
NativeGraphImageId NativeOceanWakeField::append(NativeFrameGraph& graph,NativeGraphImageId image,NativeGraphBufferId frame,
                                               NativeGraphImageId& volume) const {
    using Access=NativeGraphAccess;
    auto& f=*impl_;
    constexpr auto general=VK_IMAGE_LAYOUT_GENERAL;
    constexpr auto reads=VK_ACCESS_SHADER_READ_BIT,writes=VK_ACCESS_SHADER_WRITE_BIT;
    const NativeGraphBufferUse source{frame,0,VK_WHOLE_SIZE,compute,reads,Access::Read};
    std::vector<NativeGraphImageUse> raster{{image,{},compute,writes,general,Access::Write}};
    NativeGraphImageId result;
    if(f.pending.active) {
        std::array<NativeGraphImageId,2> id;
        for(unsigned i=0;i<2;i++) {
            auto& tex=*f.fields[i];
            id[i]=graph.importImage({tex.image,tex.range,f.initialized?general:VK_IMAGE_LAYOUT_UNDEFINED,
                f.initialized?VkPipelineStageFlags(compute|VK_PIPELINE_STAGE_VERTEX_SHADER_BIT):0u,
                f.initialized?VkAccessFlags(reads|writes):0u});
        }
        if(!f.initialized) {
            graph.addPass({"clear shallow water history",{{id[f.front],{},VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,Access::Write}}, {},{},
                [tex=f.fields[f.front].get()](VkCommandBuffer cmd){
                    constexpr VkClearColorValue zero{};
                    vkCmdClearColorImage(cmd,tex->image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&zero,1,&tex->range);
                }});
        }
        for(uint32_t step=0;step<stepCount();++step) {
            uint32_t i=f.front^(step&1u);
            bool seed=f.plan.reset&&step==0;
            Step push{seed?-1.f:f.plan.dt,(stepCount()-1-step)*f.plan.dt,
                      step?0:f.plan.offset[0],step?0:f.plan.offset[1],f.pending.omega};
            graph.addPass({seed?"seed incident waves":"advance shallow water and breakers",
                {{id[i],{},compute,reads,general,Access::Read},{id[1-i],{},compute,writes,general,Access::Write}},
                {source},{},[solve=&f.solve,i,push](VkCommandBuffer cmd){
                    solve->bind(cmd);
                    solve->dispatch(cmd,i,{side/8,side/8,1},std::as_bytes(std::span(&push,1)));
                }});
        }
        result=id[f.next];
        volume=graph.importImage({f.volume->image,f.volume->range,f.initialized?general:VK_IMAGE_LAYOUT_UNDEFINED,
            f.initialized?VkPipelineStageFlags(compute|fragment):0u,f.initialized?VkAccessFlags(reads|writes):0u});
        if(dirty()) {
            const auto mass=graph.importImage({f.mass->image,f.mass->range,f.initialized?general:VK_IMAGE_LAYOUT_UNDEFINED,
                f.initialized?VkPipelineStageFlags(compute):0u,f.initialized?VkAccessFlags(reads|writes):0u});
            graph.addPass({"reset breaker mass",{{mass,{},VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,Access::Write}},{},{},[tex=f.mass.get()](VkCommandBuffer cmd){
                    constexpr VkClearColorValue zero{};
                    vkCmdClearColorImage(cmd,tex->image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&zero,1,&tex->range);
                }});
            graph.addPass({"rasterize 3D roller particles",{{result,{},compute,reads,general,Access::Read},
                {mass,{},compute,reads|writes,general,Access::ReadWrite}},{source},{},
                [pass=&f.splat](VkCommandBuffer cmd){
                    pass->bind(cmd);pass->dispatch(cmd,0,{side/8,side/8,1});
                }});
            graph.addPass({"reconstruct breaker density and solar extinction",{{mass,{},compute,reads,general,Access::Read},
                {volume,{},compute,writes,general,Access::Write}},{source},{},
                [pass=&f.resolve](VkCommandBuffer cmd){
                    pass->bind(cmd);pass->dispatch(cmd,0,{side/8,side/8,slices});
                }});
        }
        raster.push_back({result,{},compute,reads,general,Access::Read});
    }
    if(dirty())graph.addPass({"rasterize simulation wake and persistent foam",std::move(raster),{source},
        {},[dispatch=&f.dispatch](VkCommandBuffer commands) {
            dispatch->bind(commands);
            dispatch->dispatch(commands,0,{extent.width/8,extent.height/8,1});
        }});
    return result;
}
void NativeOceanWakeField::commit() noexcept {
    auto& f=*impl_;
    f.completed=f.requested;f.front=f.next;f.initialized|=f.pending.active;f.submitted=f.pending;
}
}
