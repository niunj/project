#include "GpuProductImage.h"
#include <unistd.h>
#include <utility>

namespace vsgraysim::render {
namespace {
constexpr auto external=VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
constexpr auto signal=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
constexpr auto format=VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkImageUsageFlags usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_STORAGE_BIT|
    VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
constexpr VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
void check(VkResult r){
    if(r!=VK_SUCCESS)throw std::runtime_error("external product image: "+std::to_string(r));
}
}
bool GpuProductImage::supported(const VoxelDeviceContext& ctx) noexcept {
    VkPhysicalDeviceExternalImageFormatInfo ext{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,nullptr,external};
    VkPhysicalDeviceImageFormatInfo2 info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,&ext,
        format,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,usage,0};
    VkExternalImageFormatProperties props{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
    VkImageFormatProperties2 out{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,&props};
    constexpr auto both=VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT|VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
    return vkGetDeviceProcAddr(ctx.vk(),"vkGetSemaphoreFdKHR")&&
        vkGetPhysicalDeviceImageFormatProperties2(ctx.physical(),&info,&out)==VK_SUCCESS&&
        (props.externalMemoryProperties.externalMemoryFeatures&both)==both;
}
GpuProductImage::~GpuProductImage(){
    frame_.wait();
    if(ready_)vkDestroySemaphore(device_,ready_,nullptr);
    if(view_)vkDestroyImageView(device_,view_,nullptr);
    if(image_)vkDestroyImage(device_,image_,nullptr);
    if(memory_)vkFreeMemory(device_,memory_,nullptr);
    for(int fd:fds_)if(fd>=0)close(fd);
}
std::shared_ptr<GpuProductImage> GpuProductImage::publish(VoxelDeviceContext& ctx,VkImage src,VkExtent2D size){
    auto out=std::shared_ptr<GpuProductImage>(new GpuProductImage);
    out->create(ctx,size,nullptr);
    out->submit(ctx,size,src);
    return out;
}
std::shared_ptr<GpuProductImage> GpuProductImage::receive(VoxelDeviceContext& ctx,VkExtent2D size,
        const GpuPageExchange::Offer& offer,std::array<int,3>& fds){
    if(offer.device!=ctx.deviceId().uuid||offer.driver!=ctx.driverId()||offer.pages!=1||
       offer.pageBytes!=uint64_t(size.width)*size.height*8||offer.type>=VK_MAX_MEMORY_TYPES)
        throw std::invalid_argument("incompatible shared product");
    auto out=std::shared_ptr<GpuProductImage>(new GpuProductImage);
    out->offer_=offer;
    out->create(ctx,size,&fds);
    out->submit(ctx,size,VK_NULL_HANDLE);
    return out;
}
void GpuProductImage::create(VoxelDeviceContext& ctx,VkExtent2D size,std::array<int,3>* incoming){
    device_=ctx.vk();
    VkExternalMemoryImageCreateInfo externalInfo{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,nullptr,external};
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,&externalInfo};
    info.imageType=VK_IMAGE_TYPE_2D;info.format=format;info.extent={size.width,size.height,1};
    info.mipLevels=info.arrayLayers=1;info.samples=VK_SAMPLE_COUNT_1_BIT;info.usage=usage;
    check(vkCreateImage(device_,&info,nullptr,&image_));
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_,image_,&req);
    if(incoming){
        if(req.size!=offer_.allocation||!(req.memoryTypeBits&(1u<<offer_.type)))
            throw std::invalid_argument("incompatible image memory");
    }else{
        VkPhysicalDeviceMemoryProperties props{};
        vkGetPhysicalDeviceMemoryProperties(ctx.physical(),&props);
        uint32_t type=0;
        while(type<props.memoryTypeCount&&(!(req.memoryTypeBits&(1u<<type))||
              !(props.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)))++type;
        if(type==props.memoryTypeCount)throw std::runtime_error("no device-local image type");
        offer_={ctx.deviceId().uuid,ctx.driverId(),req.size,type,size.width*size.height*8,1};
        fds_[2]=ctx.allocator.sharedImageCreditFd(req.size);
        if(fds_[2]<0)throw std::runtime_error("no shared image credit");
    }
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,nullptr,image_,VK_NULL_HANDLE};
    VkExportMemoryAllocateInfo exporting{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,&dedicated,external};
    VkImportMemoryFdInfoKHR importing{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,&dedicated,external,incoming?(*incoming)[0]:-1};
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        incoming?static_cast<void*>(&importing):static_cast<void*>(&exporting),req.size,offer_.type};
    check(vkAllocateMemory(device_,&alloc,nullptr,&memory_));
    if(incoming)(*incoming)[0]=-1;
    check(vkBindImageMemory(device_,image_,memory_,0));
    VkExportSemaphoreCreateInfo exportSem{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,nullptr,signal};
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,incoming?nullptr:&exportSem};
    check(vkCreateSemaphore(device_,&semaphore,nullptr,&ready_));
    if(incoming){
        auto import=reinterpret_cast<PFN_vkImportSemaphoreFdKHR>(vkGetDeviceProcAddr(device_,"vkImportSemaphoreFdKHR"));
        VkImportSemaphoreFdInfoKHR input{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,nullptr,ready_,0,signal,(*incoming)[1]};
        check(import(device_,&input));
        (*incoming)[1]=-1;
        fds_[2]=std::exchange((*incoming)[2],-1);
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image=image_;view.viewType=VK_IMAGE_VIEW_TYPE_2D;view.format=format;view.subresourceRange=range;
        check(vkCreateImageView(device_,&view,nullptr,&view_));
    }else{
        auto memoryFd=reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(device_,"vkGetMemoryFdKHR"));
        auto semFd=reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(vkGetDeviceProcAddr(device_,"vkGetSemaphoreFdKHR"));
        VkMemoryGetFdInfoKHR mem{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,nullptr,memory_,external};
        VkSemaphoreGetFdInfoKHR sem{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,nullptr,ready_,signal};
        check(memoryFd(device_,&mem,&fds_[0]));
        check(semFd(device_,&sem,&fds_[1]));
    }
}
void GpuProductImage::submit(VoxelDeviceContext& ctx,VkExtent2D size,VkImage src){
    const auto family=ctx.uploadFamilies[0];
    frame_.initialize(device_,family);
    auto cmd=frame_.command;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,nullptr,VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    check(vkBeginCommandBuffer(cmd,&begin));
    constexpr VkPipelineStageFlags all=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    constexpr auto read=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    constexpr auto from=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,to=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    auto barrier=[&](VkImage image,VkImageLayout before,VkImageLayout after,VkAccessFlags a,VkAccessFlags b,
                     uint32_t owner=VK_QUEUE_FAMILY_IGNORED,uint32_t dest=VK_QUEUE_FAMILY_IGNORED){
        VkImageMemoryBarrier edge{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,a,b,before,after,owner,dest,image,range};
        vkCmdPipelineBarrier(cmd,all,all,0,0,nullptr,0,nullptr,1,&edge);
    };
    if(src){
        barrier(src,read,from,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT);
        barrier(image_,VK_IMAGE_LAYOUT_UNDEFINED,to,0,VK_ACCESS_TRANSFER_WRITE_BIT);
        VkImageCopy copy{};
        copy.srcSubresource=copy.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        copy.extent={size.width,size.height,1};
        vkCmdCopyImage(cmd,src,from,image_,to,1,&copy);
        barrier(src,from,read,VK_ACCESS_TRANSFER_READ_BIT,VK_ACCESS_SHADER_READ_BIT);
        barrier(image_,to,read,VK_ACCESS_TRANSFER_WRITE_BIT,0,family,VK_QUEUE_FAMILY_EXTERNAL);
    }else{
        barrier(image_,read,read,0,VK_ACCESS_SHADER_READ_BIT,VK_QUEUE_FAMILY_EXTERNAL,family);
    }
    check(vkEndCommandBuffer(cmd));
    VkSubmitInfo go{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    go.commandBufferCount=1;go.pCommandBuffers=&cmd;
    if(src){go.signalSemaphoreCount=1;go.pSignalSemaphores=&ready_;}
    else{go.waitSemaphoreCount=1;go.pWaitSemaphores=&ready_;go.pWaitDstStageMask=&all;}
    check(ctx.submit(go,frame_.fence));
    frame_.submitted();
}
}
