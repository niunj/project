#include "SensorTaskTimer.h"
#include "SensorReadback.h"
#include <rocky_env/SensorSubmission.h>
#include <cstring>
#include <algorithm>
#include <bit>
#include <stdexcept>
#include <string>

namespace rockyenv::sensor {
namespace {
unsigned texelBytes(VkFormat format) {
    switch(format) {
    case VK_FORMAT_R8_UNORM:case VK_FORMAT_R8_UINT:return 1;
    case VK_FORMAT_R16_SFLOAT:case VK_FORMAT_D16_UNORM:case VK_FORMAT_R8G8_UNORM:return 2;
    case VK_FORMAT_R32_SFLOAT:case VK_FORMAT_R32_UINT:case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_R16G16_SFLOAT:case VK_FORMAT_R8G8B8A8_UNORM:case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_B8G8R8A8_UNORM:case VK_FORMAT_B8G8R8A8_SRGB:return 4;
    case VK_FORMAT_R32G32_SFLOAT:case VK_FORMAT_R16G16B16A16_SFLOAT:return 8;
    case VK_FORMAT_R32G32B32A32_SFLOAT:case VK_FORMAT_R32G32B32A32_UINT:return 16;
    default:throw std::invalid_argument("unsupported sensor staging format");
    }
}
void check(VkResult result,const char* operation) {
    if(result!=VK_SUCCESS)throw std::runtime_error(std::string(operation)+" failed ("+std::to_string(result)+")");
}
uint32_t stagingType(VkPhysicalDevice physical,uint32_t allowed) {
    VkPhysicalDeviceMemoryProperties memory{};
    vkGetPhysicalDeviceMemoryProperties(physical,&memory);
    constexpr VkMemoryPropertyFlags host=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for(auto need:{VkMemoryPropertyFlags(host|VK_MEMORY_PROPERTY_HOST_CACHED_BIT),host})
        for(uint32_t i=0;i<memory.memoryTypeCount;++i)
            if((allowed&(1u<<i))&&(memory.memoryTypes[i].propertyFlags&need)==need)return i;
    throw std::runtime_error("no coherent sensor staging memory");
}
}
SensorReadback::~SensorReadback() {
    if(pool_)vkDestroyCommandPool(device_,pool_,nullptr);
    if(buffer_)vkDestroyBuffer(device_,buffer_,nullptr);
}
VkCommandBuffer SensorReadback::begin(const SensorDevice& host,VkDeviceSize bytes) {
    if(!bytes||bytes>limit)throw std::invalid_argument("invalid sensor staging capacity");
    if(device_&&device_!=host.vk())throw std::logic_error("sensor staging changed device");
    device_=host.vk();
    if(!pool_) {
        VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        info.queueFamilyIndex=host.queueFamily();
        info.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        check(vkCreateCommandPool(device_,&info,nullptr,&pool_),"create sensor readback pool");
    }
    if(!command_) {
        VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        info.commandPool=pool_;
        info.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        info.commandBufferCount=1;
        check(vkAllocateCommandBuffers(device_,&info,&command_),"allocate sensor readback command");
    }
    check(vkResetCommandPool(device_,pool_,0),"reset sensor readback pool");
    if(bytes>capacity_) {
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        info.size=std::bit_ceil(std::max<VkDeviceSize>(bytes,4096));
        VkBuffer next{};
        check(vkCreateBuffer(device_,&info,nullptr,&next),"create sensor staging buffer");
        try {
            VkMemoryRequirements needs{};
            vkGetBufferMemoryRequirements(device_,next,&needs);
            auto type=stagingType(host.physical(),needs.memoryTypeBits);
            auto slice=vsgraysim::render::VoxelGpuAllocator::bindBuffer(device_,next,type,true);
            if(buffer_)vkDestroyBuffer(device_,buffer_,nullptr);
            buffer_=next;
            allocation_=std::move(slice);
            capacity_=info.size;
        } catch(...) {vkDestroyBuffer(device_,next,nullptr);throw;}
    }
    VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    info.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    check(vkBeginCommandBuffer(command_,&info),"begin sensor readback");
    return command_;
}

void SensorReadback::copy(const SensorDevice& host,SensorSubmission& queue,
                          std::span<const Source> sources,uint64_t timeout,
                          const std::function<void(VkCommandBuffer)>& executeAndWait,const native::SensorTaskTimer* timer) {
    if(sources.empty())return;
    VkDeviceSize total=0;
    std::vector<VkDeviceSize> offsets;
    for(const auto& r:sources) {
        if(bool(r.image)==bool(r.buffer)||bool(r.destination)==bool(r.rgba)||!r.bytes||r.bytes%4||r.bytes>limit-total)
            throw std::invalid_argument("invalid sensor readback or batch exceeds 256 MiB");
        if(r.rgba&&(!r.image||r.format!=VK_FORMAT_R32G32B32A32_SFLOAT))
            throw std::invalid_argument("expected linear RGBA32F image");
        if(r.buffer&&r.bytes>r.capacity)throw std::invalid_argument("readback exceeds sensor buffer");
        if(r.image) {
            const auto level=r.range.baseMipLevel;
            if(level>=32||r.layout==VK_IMAGE_LAYOUT_UNDEFINED||!r.range.aspectMask)
                throw std::invalid_argument("invalid readback subresource");
            VkDeviceSize bytes=texelBytes(r.format);
            for(auto dim:{r.extent.width,r.extent.height,r.extent.depth}) {
                const auto size=std::max(1u,dim>>level);
                if(!dim||size>limit/bytes)throw std::invalid_argument("invalid sensor image extent");
                bytes*=size;
            }
            if(bytes!=r.bytes)throw std::invalid_argument("mismatched sensor readback size");
        }
        offsets.push_back(total);
        total+=(r.bytes+15)&~VkDeviceSize(15);
    }
    auto cb=begin(host,total);
    VkMemoryBarrier before{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    before.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT;
    before.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&before,0,nullptr,0,nullptr);
    for(size_t i=0;i<sources.size();++i) {
        const auto& r=sources[i];
        if(r.buffer) {
            VkBufferCopy copy{0,offsets[i],r.bytes};
            vkCmdCopyBuffer(cb,r.buffer,buffer_,1,&copy);
            continue;
        }
        const auto level=r.range.baseMipLevel;
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.oldLayout=r.layout;
        barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.image=r.image;
        barrier.subresourceRange={r.range.aspectMask,level,1,r.range.baseArrayLayer,1};
        barrier.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_MEMORY_READ_BIT;
        barrier.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
        vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        VkBufferImageCopy copy{};
        copy.bufferOffset=offsets[i];
        copy.imageSubresource={r.range.aspectMask,level,r.range.baseArrayLayer,1};
        copy.imageExtent={std::max(1u,r.extent.width>>level),std::max(1u,r.extent.height>>level),std::max(1u,r.extent.depth>>level)};
        vkCmdCopyImageToBuffer(cb,r.image,barrier.newLayout,buffer_,1,&copy);
        std::swap(barrier.oldLayout,barrier.newLayout);
        std::swap(barrier.srcAccessMask,barrier.dstAccessMask);
        vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    }
    VkMemoryBarrier after{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    after.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    after.dstAccessMask=VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&after,0,nullptr,0,nullptr);
    if(timer)timer->mark(cb,4);
    check(vkEndCommandBuffer(cb),"end batch readback");
    if(executeAndWait)executeAndWait(cb);
    else {
        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        info.commandBufferCount=1;
        info.pCommandBuffers=&cb;
        queue.enqueue(info);
        try {queue.wait(timeout);}
        catch(...) {host.waitIdle();throw;}
    }
    for(size_t i=0;i<sources.size();++i){
        const auto& r=sources[i];
        auto src=data()+offsets[i];
        if(r.rgba){
            auto first=reinterpret_cast<const float*>(src);
            r.rgba->assign(first,first+r.bytes/sizeof(float));
        }else std::memcpy(r.destination,src,size_t(r.bytes));
    }
}
}
