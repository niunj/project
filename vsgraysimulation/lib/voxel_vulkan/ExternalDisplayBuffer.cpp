#include <vsgraysim/render/ExternalDisplayBuffer.h>
#include "VoxelDeviceContext.h"
#include <stdexcept>
#include <unistd.h>

namespace vsgraysim::render {
namespace {
constexpr auto memoryType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
constexpr auto semaphoreType=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
void check(VkResult result,const char* what){
    if(result!=VK_SUCCESS)throw std::runtime_error(std::string(what)+" ("+std::to_string(result)+")");
}
}
VkDevice ExternalDisplayBuffer::device() const {return context_->vk();}
ExternalDisplayBuffer::~ExternalDisplayBuffer(){
    for(auto fd:descriptors_)if(fd>=0)::close(fd);
    vkDestroySemaphore(device(),returned_,nullptr);
    vkDestroySemaphore(device(),ready_,nullptr);
    vkDestroyBuffer(device(),buffer_,nullptr);
    vkFreeMemory(device(),memory_,nullptr);
}

std::shared_ptr<ExternalDisplayBuffer> ExternalDisplayBuffer::create(
    std::shared_ptr<VoxelDeviceContext> context,VkPhysicalDevice physical,VkExtent2D extent){
    if(!context||context->physical()!=physical||!extent.width||!extent.height||
       VkDeviceSize(extent.width)*extent.height>UINT64_MAX/4)
        throw std::invalid_argument("invalid external display");
    return allocate(std::move(context),VkDeviceSize(extent.width)*extent.height*4,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT);
}

std::shared_ptr<ExternalDisplayBuffer> ExternalDisplayBuffer::allocate(
    std::shared_ptr<VoxelDeviceContext> context,VkDeviceSize size,VkBufferUsageFlags usage){
    const auto device=context->vk();
    const auto physical=context->physical();
    auto memFd=reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(device,"vkGetMemoryFdKHR"));
    auto semFd=reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(vkGetDeviceProcAddr(device,"vkGetSemaphoreFdKHR"));
    if(!memFd||!semFd)throw std::runtime_error("Vulkan external FD extensions unavailable");
    VkPhysicalDeviceExternalBufferInfo query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO};
    query.usage=usage;
    query.handleType=memoryType;
    VkExternalBufferProperties props{VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
    vkGetPhysicalDeviceExternalBufferProperties(physical,&query,&props);
    VkPhysicalDeviceExternalSemaphoreInfo sq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO};
    sq.handleType=semaphoreType;
    VkExternalSemaphoreProperties sp{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
    vkGetPhysicalDeviceExternalSemaphoreProperties(physical,&sq,&sp);
    if(!(props.externalMemoryProperties.externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT)||
       !(sp.externalSemaphoreFeatures&VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT))
        throw std::runtime_error("unsupported Vulkan external display handles");

    auto out=std::shared_ptr<ExternalDisplayBuffer>(new ExternalDisplayBuffer);
    out->context_=std::move(context);
    out->bytes_=size;
    VkExternalMemoryBufferCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,nullptr,memoryType};
    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,&external};
    buffer.size=out->bytes_;
    buffer.usage=query.usage;
    check(vkCreateBuffer(device,&buffer,nullptr,&out->buffer_),"create video buffer");
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device,out->buffer_,&req);
    VkPhysicalDeviceMemoryProperties heap{};
    vkGetPhysicalDeviceMemoryProperties(physical,&heap);
    uint32_t index=0;
    while(index<heap.memoryTypeCount&&(!(req.memoryTypeBits&(1u<<index))||
        !(heap.memoryTypes[index].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)))++index;
    if(index==heap.memoryTypeCount)throw std::runtime_error("external device-local memory unavailable");
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.buffer=out->buffer_;
    VkExportMemoryAllocateInfo exp{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,&dedicated,memoryType};
    VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,&exp,req.size,index};
    out->allocation_=req.size;
    out->typeIndex_=index;
    check(vkAllocateMemory(device,&info,nullptr,&out->memory_),"allocate video surface");
    out->accounting_=out->context_->allocator.trackExternal(req.size,false);
    check(vkBindBufferMemory(device,out->buffer_,out->memory_,0),"bind video surface");
    VkMemoryGetFdInfoKHR get{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,nullptr,out->memory_,memoryType};
    check(memFd(device,&get,&out->descriptors_[0]),"export video memory");
    auto makeSemaphore=[&](VkSemaphore& s,int& fd){
        VkExportSemaphoreCreateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,nullptr,semaphoreType};
        VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,&exportInfo};
        check(vkCreateSemaphore(device,&sem,nullptr,&s),"create video semaphore");
        VkSemaphoreGetFdInfoKHR f{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,nullptr,s,semaphoreType};
        check(semFd(device,&f,&fd),"export video semaphore");
    };
    makeSemaphore(out->ready_,out->descriptors_[1]);
    makeSemaphore(out->returned_,out->descriptors_[2]);
    return out;
}
void ExternalDisplayBuffer::acquire(VkCommandBuffer cmd) const {
    if(!reused_)return;
    VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,nullptr,0,VK_ACCESS_SHADER_WRITE_BIT,
        VK_QUEUE_FAMILY_EXTERNAL,context_->uploadFamilies[0],buffer_,0,VK_WHOLE_SIZE};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0,0,nullptr,1,&b,0,nullptr);
}
void ExternalDisplayBuffer::release(VkCommandBuffer cmd) const {
    VkBufferMemoryBarrier b{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,nullptr,VK_ACCESS_SHADER_WRITE_BIT,0,
        context_->uploadFamilies[0],VK_QUEUE_FAMILY_EXTERNAL,buffer_,0,VK_WHOLE_SIZE};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0,0,nullptr,1,&b,0,nullptr);
}
}
