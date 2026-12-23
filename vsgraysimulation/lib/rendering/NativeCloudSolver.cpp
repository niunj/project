#include <tasks/GpuDevices.h>
#include <vsgraysim/render/NativeCloudSolver.h>
#include <vsgraysim/render/CloudParameterBlock.h>
#include "NativeComputeResources.h"
#include "VoxelDeviceContext.h"
#include "VulkanComputeDispatch.h"
#include <array>
#include <bit>
#include <cstring>

namespace vsgraysim::render {
namespace {
#include "cloud_voxel_seed.h"
#include "cloud_voxel_advect.h"
#include "cloud_voxel_advect_reverse.h"
#include "cloud_voxel_advect_correct.h"
#include "cloud_voxel_microphysics.h"
#include "cloud_voxel_rain.h"
#include "cloud_voxel_divergence.h"
#include "cloud_voxel_pressure.h"
#include "cloud_voxel_project.h"
#include "cloud_voxel_copy.h"

using namespace detail;
using Block=std::array<glm::vec4,120>;
static_assert(sizeof(Block)==1920);
struct MappedBuffer {
    VkDevice device{};
    VkBuffer buffer{};
    VoxelGpuAllocator::Slice slice;
    ~MappedBuffer(){if(buffer)vkDestroyBuffer(device,buffer,nullptr);}
    void create(VkDevice d,const VkPhysicalDeviceMemoryProperties& memory,VkDeviceSize size,VkBufferUsageFlags usage) {
        device=d;
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size=size;
        info.usage=usage;
        checkCompute(vkCreateBuffer(d,&info,nullptr,&buffer),"cloud buffer");
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(d,buffer,&requirements);
        const auto type=computeMemoryType(requirements.memoryTypeBits,memory,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
            usage==VK_BUFFER_USAGE_TRANSFER_DST_BIT?VK_MEMORY_PROPERTY_HOST_CACHED_BIT:VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        slice=VoxelGpuAllocator::bindBuffer(d,buffer,type,true);
    }
    void sync(bool write) const {
        if(slice.coherent)return;
        const auto range=slice.range();
        checkCompute(write?vkFlushMappedMemoryRanges(device,1,&range):vkInvalidateMappedMemoryRanges(device,1,&range),
                     "cloud host visibility");
    }
};
void barrier(VkCommandBuffer cmd,VkPipelineStageFlags src,VkAccessFlags srcAccess,
             VkPipelineStageFlags dst,VkAccessFlags dstAccess) {
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask=srcAccess;
    b.dstAccessMask=dstAccess;
    vkCmdPipelineBarrier(cmd,src,dst,0,1,&b,0,nullptr,0,nullptr);
}
constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
constexpr auto transfer=VK_PIPELINE_STAGE_TRANSFER_BIT;
constexpr auto accessRW=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
}

struct NativeCloudSolver::Impl {
    GpuVoxelCloudConfig config;
    std::shared_ptr<VoxelDeviceContext> context;
    VkDevice device{};
    VkExtent3D extent;
    std::array<std::shared_ptr<NativeComputeImage>,9> images;
    struct DisplayCopy {
        std::shared_ptr<VoxelDeviceContext> owner;
        std::shared_ptr<NativeComputeImage> source;
        MappedBuffer mapped;
        VoxelFrameContext transferFrame; // destroyed first, waits before releasing image
    };
    std::shared_ptr<DisplayCopy> display;
    uint32_t family{};
    VkPhysicalDevice physical{};
    std::array<MappedBuffer,VoxelFrameContext::count> parameters;
    MappedBuffer output;
    std::unique_ptr<VulkanComputeDispatch> pipeline;
    std::array<VoxelFrameContext,VoxelFrameContext::count> frames;
    uint64_t revision=0,readRevision=0;
    uint32_t slot=0;
    bool reset=true;

    explicit Impl(GpuVoxelCloudConfig c):config(c),extent{c.width,c.height,c.depth} {
        if(c.width<8||c.height<8||c.depth<8||!std::isfinite(glm::length(c.originMetres))||
           !std::isfinite(c.voxelSizeMetres)||c.voxelSizeMetres<=0||c.pressureIterations<2||
           c.pressureIterations>256||!c.maxColliders||c.maxColliders>32||
           uint64_t(c.width)*c.height>4000000u/c.depth)
            throw std::invalid_argument("invalid native cloud domain");
        config.pressureIterations+=config.pressureIterations&1u;
        auto instance=VoxelDeviceContext::defaultInstance();
        const auto adapter=gpu_tasks::choose(instance->vk(),gpu_tasks::Role::Environment).adapter;
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(adapter.physical,&properties);
        if(std::max({c.width,c.height,c.depth})>properties.limits.maxImageDimension3D||
           properties.limits.maxPerStageDescriptorStorageImages<9||
           !supportsImageFormat(adapter.physical,VK_FORMAT_R32G32B32A32_SFLOAT,
               VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT))
            throw std::runtime_error("native cloud domain unsupported by this GPU");
        context=VoxelDeviceContext::acquire(instance,adapter);
        device=context->vk();
        family=adapter.graphics;
        physical=adapter.physical;
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(adapter.physical,&memory);
        std::array<VkDescriptorImageInfo,9> descriptors{};
        for(size_t i=0;i<images.size();++i) {
            images[i]=std::make_shared<NativeComputeImage>(device,memory,VkExtent2D{c.width,c.height},
                VK_FORMAT_R32G32B32A32_SFLOAT,VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,1,c.depth);
            descriptors[i]={VK_NULL_HANDLE,images[i]->view,VK_IMAGE_LAYOUT_GENERAL};
        }
        std::array<VkDescriptorSetLayoutBinding,10> bindings{};
        for(uint32_t i=0;i<bindings.size();++i)
            bindings[i]={i,i==4?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
        pipeline=std::make_unique<VulkanComputeDispatch>(device,cloud_voxel_seed,bindings,frames.size(),16);
        for(auto code:std::array<std::span<const uint32_t>,9>{cloud_voxel_advect,cloud_voxel_advect_reverse,
            cloud_voxel_advect_correct,cloud_voxel_microphysics,cloud_voxel_rain,cloud_voxel_divergence,
            cloud_voxel_pressure,cloud_voxel_project,cloud_voxel_copy})pipeline->addKernel(code);
        for(uint32_t i=0;i<frames.size();++i) {
            frames[i].initialize(device,adapter.graphics);
            parameters[i].create(device,memory,sizeof(Block),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
            VkDescriptorBufferInfo buffer{parameters[i].buffer,0,sizeof(Block)};
            pipeline->update(i,descriptors,{&buffer,1});
        }
        output.create(device,memory,size_t(c.width)*c.height*c.depth*sizeof(glm::vec4),VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    }
    VkCommandBuffer begin() {
        auto& frame=frames[slot];
        checkCompute(frame.wait(),"wait cloud slot");
        checkCompute(vkResetCommandPool(device,frame.commands,0),"reset cloud commands");
        VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        info.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        checkCompute(vkBeginCommandBuffer(frame.command,&info),"begin cloud commands");
        return frame.command;
    }
    void submit(bool wait) {
        auto& frame=frames[slot];
        checkCompute(vkEndCommandBuffer(frame.command),"end cloud commands");
        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        info.commandBufferCount=1;
        info.pCommandBuffers=&frame.command;
        checkCompute(vkResetFences(device,1,&frame.fence),"reset cloud fence");
        checkCompute(context->submitLane(context->queueCount()-1,info,frame.fence),"submit cloud commands");
        frame.submitted();
        slot=(slot+1)%frames.size();
        if(wait)checkCompute(frame.wait(),"read cloud volume");
    }
    void advance(const GpuVoxelCloudFrame& input,uint32_t steps) {
        Block block{};
        packCloudParameters(config,input,steps,block);
        const auto cmd=begin();
        auto& params=parameters[slot];
        std::memcpy(params.slice.mapped,block.data(),sizeof(block));
        params.sync(true);
        if(!revision) {
            std::array<VkImageMemoryBarrier,9> transitions{};
            for(size_t i=0;i<images.size();++i)
                transitions[i]={VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,0,accessRW,
                    VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_GENERAL,VK_QUEUE_FAMILY_IGNORED,
                    VK_QUEUE_FAMILY_IGNORED,images[i]->image,computeColorRange};
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,compute,0,0,nullptr,0,nullptr,
                                 uint32_t(transitions.size()),transitions.data());
        } else barrier(cmd,compute|transfer,accessRW|VK_ACCESS_TRANSFER_READ_BIT,compute,accessRW);
        const VkExtent3D groups{(extent.width+3)/4,(extent.height+3)/4,(extent.depth+3)/4};
        auto dispatch=[&](uint32_t kernel,uint32_t x=0,uint32_t y=0) {
            const uint32_t push[]{x,y,0,0};
            pipeline->bind(cmd,kernel);
            pipeline->dispatch(cmd,slot,groups,std::as_bytes(std::span(push)));
            barrier(cmd,compute,accessRW,compute,accessRW);
        };
        for(uint32_t step=0;step<steps;++step) {
            const bool initial=reset&&step==0;
            dispatch(0,initial,config.weatherSeed);
            for(uint32_t k=1;k<=5;++k)dispatch(k);
            dispatch(6,!initial,std::bit_cast<uint32_t>(.8f));
            for(uint32_t k=0;k<config.pressureIterations;++k)dispatch(7,k&1u);
            dispatch(8);
            dispatch(9);
        }
        submit(false);
        reset=false;
        revision+=steps;
    }
    // state0, velocity0, pressure0 (the uniform binding at index 4 is not an image).
    void transferState(glm::vec4* save,const glm::vec4* load) {
        if(!revision)throw std::logic_error("initialize cloud before checkpoint I/O");
        const size_t cells=size_t(extent.width)*extent.height*extent.depth;
        readRevision=0;
        for(const auto i:{0,2,4}){
            auto cmd=begin();
            VkBufferImageCopy copy{};
            copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
            copy.imageExtent=extent;
            if(load){
                std::memcpy(output.slice.mapped,load,cells*sizeof(glm::vec4));
                output.sync(true);
                barrier(cmd,compute|transfer|VK_PIPELINE_STAGE_HOST_BIT,accessRW|VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_HOST_WRITE_BIT,
                        transfer,VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT);
                vkCmdCopyBufferToImage(cmd,output.buffer,images[i]->image,VK_IMAGE_LAYOUT_GENERAL,1,&copy);
                barrier(cmd,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,compute|transfer,accessRW|VK_ACCESS_TRANSFER_READ_BIT);
                submit(true);
                load+=cells;
            }else{
                barrier(cmd,compute|transfer,accessRW|VK_ACCESS_TRANSFER_WRITE_BIT,transfer,VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT);
                vkCmdCopyImageToBuffer(cmd,images[i]->image,VK_IMAGE_LAYOUT_GENERAL,output.buffer,1,&copy);
                barrier(cmd,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT);
                submit(true);
                output.sync(false);
                std::memcpy(save,output.slice.mapped,cells*sizeof(glm::vec4));
                save+=cells;
            }
        }
    }
    void recordRead(VkCommandBuffer cmd,VkBuffer target) {
        barrier(cmd,compute|transfer,VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT,transfer,VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy copy{};
        copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        copy.imageExtent=extent;
        vkCmdCopyImageToBuffer(cmd,images[0]->image,VK_IMAGE_LAYOUT_GENERAL,target,1,&copy);
        barrier(cmd,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT);
    }
    NativeCloudSolver::Readback stage() {
        if(!revision)throw std::logic_error("cloud not initialized");
        const auto count=size_t(extent.width)*extent.height*extent.depth;
        if(!display||display.use_count()!=1){
            auto next=std::make_shared<DisplayCopy>();
            next->owner=context;
            next->source=images[0];
            next->transferFrame.initialize(device,family);
            VkPhysicalDeviceMemoryProperties memory{};
            vkGetPhysicalDeviceMemoryProperties(physical,&memory);
            next->mapped.create(device,memory,count*sizeof(glm::vec4),VK_BUFFER_USAGE_TRANSFER_DST_BIT);
            display=std::move(next);
        }
        auto& f=display->transferFrame;
        checkCompute(f.wait(),"retire cloud copy");
        checkCompute(vkResetCommandPool(device,f.commands,0),"reset cloud copy");
        VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        info.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        checkCompute(vkBeginCommandBuffer(f.command,&info),"begin cloud copy");
        recordRead(f.command,display->mapped.buffer);
        checkCompute(vkEndCommandBuffer(f.command),"end cloud copy");
        VkSubmitInfo submission{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submission.commandBufferCount=1;
        submission.pCommandBuffers=&f.command;
        checkCompute(vkResetFences(device,1,&f.fence),"reset cloud copy fence");
        checkCompute(context->submitLane(context->queueCount()-1,submission,f.fence),"submit cloud copy");
        f.submitted();
        return [copy=display,count]{
            checkCompute(copy->transferFrame.wait(),"complete cloud copy");
            copy->mapped.sync(false);
            return std::span<const glm::vec4>(static_cast<const glm::vec4*>(copy->mapped.slice.mapped),count);
        };
    }
    std::span<const glm::vec4> read() {
        if(!revision)throw std::logic_error("cloud not initialized");
        if(readRevision!=revision) {
            recordRead(begin(),output.buffer);
            submit(true);
            output.sync(false);
            readRevision=revision;
        }
        return {static_cast<const glm::vec4*>(output.slice.mapped),size_t(extent.width)*extent.height*extent.depth};
    }
};

NativeCloudSolver::NativeCloudSolver(GpuVoxelCloudConfig c):impl_(std::make_unique<Impl>(c)){}
NativeCloudSolver::~NativeCloudSolver()=default;
void NativeCloudSolver::advance(const GpuVoxelCloudFrame& frame,uint32_t steps){impl_->advance(frame,steps);}
void NativeCloudSolver::reset(){impl_->reset=true;}
std::vector<glm::vec4> NativeCloudSolver::checkpoint(){
    const auto& e=impl_->extent;
    std::vector<glm::vec4> data(size_t(e.width)*e.height*e.depth*3);
    impl_->transferState(data.data(),nullptr);
    return data;
}
void NativeCloudSolver::restore(uint64_t revision,std::span<const glm::vec4> data){
    const auto& e=impl_->extent;
    if(!revision||data.size()!=size_t(e.width)*e.height*e.depth*3)throw std::invalid_argument("invalid cloud checkpoint");
    impl_->transferState(nullptr,data.data());
    impl_->revision=revision;
    impl_->reset=false;
}
NativeCloudSolver::Readback NativeCloudSolver::stageThermodynamics(){return impl_->stage();}
std::span<const glm::vec4> NativeCloudSolver::readThermodynamics(){return impl_->read();}
const GpuVoxelCloudConfig& NativeCloudSolver::config() const{return impl_->config;}
uint64_t NativeCloudSolver::revision() const{return impl_->revision;}
}
