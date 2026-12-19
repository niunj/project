#include "VoxelFrameContext.h"
#include <stdexcept>
namespace vsgraysim::render {
thread_local uint32_t VoxelFrameContext::index=0;
thread_local VoxelFrameContext* VoxelFrameContext::last=nullptr;
VoxelFrameContext::Recording::Recording(uint32_t i,VoxelFrameContext* f):saved(index),previous(last){index=i;last=f;}
VoxelFrameContext::Recording::~Recording(){index=saved;last=previous;}
void VoxelFrameContext::initialize(VkDevice dev,uint32_t family,uint32_t transferFamily) {
    device=dev;
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex=family;
    VkFenceCreateInfo create{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if(vkCreateCommandPool(device,&pool,nullptr,&commands)!=VK_SUCCESS||
       vkCreateFence(device,&create,nullptr,&fence)!=VK_SUCCESS)
        throw std::runtime_error("create voxel frame arena");
    VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    info.commandPool=commands;
    info.commandBufferCount=1;
    info.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    if(vkAllocateCommandBuffers(device,&info,&command)!=VK_SUCCESS)
        throw std::runtime_error("allocate voxel frame commands");
    if(transferFamily!=VK_QUEUE_FAMILY_IGNORED&&transferFamily!=family) {
        pool.queueFamilyIndex=transferFamily;
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if(vkCreateCommandPool(device,&pool,nullptr,&transferPool)!=VK_SUCCESS||
           vkCreateSemaphore(device,&semaphore,nullptr,&transferReady)!=VK_SUCCESS)
            throw std::runtime_error("create voxel transfer arena");
        info.commandPool=transferPool;
        if(vkAllocateCommandBuffers(device,&info,&transferCommand)!=VK_SUCCESS)
            throw std::runtime_error("allocate voxel transfer commands");
    }
}
void VoxelFrameContext::initializeCompute(uint32_t family) {
    VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool.queueFamilyIndex=family;
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    if(vkCreateCommandPool(device,&pool,nullptr,&computePool)!=VK_SUCCESS||
       vkCreateSemaphore(device,&sem,nullptr,&computeReady)!=VK_SUCCESS)
        throw std::runtime_error("create async compute arena");
    VkCommandBufferAllocateInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    info.commandPool=computePool;
    info.commandBufferCount=1;
    info.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    if(vkAllocateCommandBuffers(device,&info,&computeCommand)!=VK_SUCCESS)
        throw std::runtime_error("allocate async compute commands");
}
VkResult VoxelFrameContext::wait(uint64_t timeout) {
    if(!active)return VK_SUCCESS;
    const auto result=vkWaitForFences(device,1,&fence,VK_TRUE,timeout);
    if(result==VK_SUCCESS) {
        active=false;
        for(auto& free:retired)free();
        retired.clear();
    }
    return result;
}
void VoxelFrameContext::orderHistory() const {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    barrier.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT;
    barrier.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0,1,&barrier,0,nullptr,0,nullptr);
}
VoxelFrameContext::~VoxelFrameContext(){
    if(!device)return;
    wait();
    for(auto& free:retired)free();
    vkDestroyCommandPool(device,computePool,nullptr);
    vkDestroySemaphore(device,computeReady,nullptr);
    vkDestroyCommandPool(device,transferPool,nullptr);
    vkDestroySemaphore(device,transferReady,nullptr);
    vkDestroyCommandPool(device,commands,nullptr);
    vkDestroyFence(device,fence,nullptr);
    vkDestroyQueryPool(device,timestamps,nullptr);
    vkDestroyDescriptorPool(device,descriptorPool,nullptr);
}
}
