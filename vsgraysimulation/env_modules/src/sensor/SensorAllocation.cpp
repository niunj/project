#include "SensorAllocation.h"
#include <stdexcept>

namespace rockyenv::sensor {
namespace {
uint32_t memoryType(VkPhysicalDevice gpu,uint32_t mask,VkMemoryPropertyFlags flags) {
    VkPhysicalDeviceMemoryProperties types{};
    vkGetPhysicalDeviceMemoryProperties(gpu,&types);
    for(uint32_t i=0;i<types.memoryTypeCount;++i)
        if((mask&(1u<<i))&&(types.memoryTypes[i].propertyFlags&flags)==flags)return i;
    throw std::runtime_error("no compatible sensor target memory");
}
}
SensorAllocation::~SensorAllocation() {
    if(view_)vkDestroyImageView(owner_->vk(),view_,nullptr);
    if(image_)vkDestroyImage(owner_->vk(),image_,nullptr);
    if(buffer_)vkDestroyBuffer(owner_->vk(),buffer_,nullptr);
}
void SensorAllocation::storage(VkDeviceSize bytes,bool mapped,VkBufferUsageFlags extraUsage) {
    if(!owner_||buffer_||image_||!bytes)throw std::invalid_argument("invalid sensor storage");
    const auto d=owner_->vk();
    VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    info.size=bytes;
    info.usage=storageUsage|extraUsage;
    if(vkCreateBuffer(d,&info,nullptr,&buffer_)!=VK_SUCCESS)throw std::runtime_error("create sensor storage failed");
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(d,buffer_,&req);
    const auto type=memoryType(owner_->physical(),req.memoryTypeBits,mapped?
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT:VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    memory_=vsgraysim::render::VoxelGpuAllocator::bindBuffer(d,buffer_,type,mapped);
}
void SensorAllocation::target(VkExtent2D size,VkFormat format,VkImageUsageFlags usage,VkImageAspectFlags aspect,uint32_t layers,bool array) {
    if(!owner_||buffer_||image_||!size.width||!size.height||!layers)throw std::invalid_argument("invalid sensor target");
    const auto d=owner_->vk();
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType=VK_IMAGE_TYPE_2D;
    ci.extent={size.width,size.height,1};
    ci.format=format;
    ci.samples=VK_SAMPLE_COUNT_1_BIT;
    ci.mipLevels=1;ci.arrayLayers=layers;
    ci.usage=usage;
    if(vkCreateImage(d,&ci,nullptr,&image_)!=VK_SUCCESS)throw std::runtime_error("create sensor image failed");
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(d,image_,&req);
    const auto type=memoryType(owner_->physical(),req.memoryTypeBits,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    memory_=vsgraysim::render::VoxelGpuAllocator::bindImage(d,image_,type);
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image=image_;
    view.viewType=array||layers>1?VK_IMAGE_VIEW_TYPE_2D_ARRAY:VK_IMAGE_VIEW_TYPE_2D;
    view.format=format;
    view.subresourceRange={aspect,0,1,0,layers};
    if(vkCreateImageView(d,&view,nullptr,&view_)!=VK_SUCCESS)throw std::runtime_error("create sensor view failed");
}
}
