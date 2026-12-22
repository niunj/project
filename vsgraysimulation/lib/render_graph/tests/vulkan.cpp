// Standalone hardware smoke test. No production device factory or window needed.
#include <vsgraysim/render/NativeFrameGraph.h>
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace vsgraysim::render;
namespace {
void check(VkResult result) {
    if(result!=VK_SUCCESS)throw std::runtime_error("Vulkan result "+std::to_string(result));
}
struct Fixture {
    VkInstance instance{};
    VkDevice device{};
    VkSemaphore semaphore{};
    VkFence fence{};
    VkBuffer buffer{};
    VkDeviceMemory memory{};
    std::array<VkCommandPool,2> pools{};
    ~Fixture() {
        if(device) {
            vkDeviceWaitIdle(device);
            for(auto pool:pools)vkDestroyCommandPool(device,pool,nullptr);
            vkDestroySemaphore(device,semaphore,nullptr);
            vkDestroyFence(device,fence,nullptr);
            vkDestroyBuffer(device,buffer,nullptr);
            vkFreeMemory(device,memory,nullptr);
            vkDestroyDevice(device,nullptr);
        }
        if(instance)vkDestroyInstance(instance,nullptr);
    }
    VkCommandBuffer begin(uint32_t slot,uint32_t family) {
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.queueFamilyIndex=family;
        check(vkCreateCommandPool(device,&pool,nullptr,&pools[slot]));
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool=pools[slot];
        alloc.commandBufferCount=1;
        VkCommandBuffer command{};
        check(vkAllocateCommandBuffers(device,&alloc,&command));
        VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        check(vkBeginCommandBuffer(command,&info));
        return command;
    }
};
}

int main() try {
    Fixture f;
    VkInstanceCreateInfo instance{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    auto created=vkCreateInstance(&instance,nullptr,&f.instance);
    if(created==VK_ERROR_INCOMPATIBLE_DRIVER)return 77;
    check(created);
    uint32_t count=0;
    check(vkEnumeratePhysicalDevices(f.instance,&count,nullptr));
    if(!count)return 77;
    std::vector<VkPhysicalDevice> devices(count);
    check(vkEnumeratePhysicalDevices(f.instance,&count,devices.data()));
    auto gpu=devices.front();
    VkPhysicalDeviceProperties info{};
    for(auto dev:devices) {
        vkGetPhysicalDeviceProperties(dev,&info);
        if(info.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU){gpu=dev;break;}
    }
    vkGetPhysicalDeviceProperties(gpu,&info);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu,&count,nullptr);
    std::vector<VkQueueFamilyProperties> props(count);
    vkGetPhysicalDeviceQueueFamilyProperties(gpu,&count,props.data());
    uint32_t graphics=UINT32_MAX,dma=UINT32_MAX;
    for(uint32_t i=0;i<count;++i) {
        const auto bits=props[i].queueFlags;
        if(bits&VK_QUEUE_GRAPHICS_BIT)graphics=i;
        if((bits&VK_QUEUE_TRANSFER_BIT)&&!(bits&(VK_QUEUE_COMPUTE_BIT|VK_QUEUE_GRAPHICS_BIT)))dma=i;
    }
    if(graphics==UINT32_MAX)return 77;
    if(dma==UINT32_MAX)dma=graphics;
    std::cout<<info.deviceName<<" graphics="<<graphics<<" transfer="<<dma<<'\n';
    const float priority=1;
    const std::array families{graphics,dma};
    std::array<VkDeviceQueueCreateInfo,2> queues{};
    for(unsigned i=0;i<2;++i)
        queues[i]={VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,nullptr,0,families[i],1,&priority};
    VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    device.queueCreateInfoCount=graphics==dma?1:2;
    device.pQueueCreateInfos=queues.data();
    check(vkCreateDevice(gpu,&device,nullptr,&f.device));
    VkQueue g{},t{};
    vkGetDeviceQueue(f.device,graphics,0,&g);
    vkGetDeviceQueue(f.device,dma,0,&t);
    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer.size=8;
    buffer.usage=VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if(graphics!=dma) {
        buffer.sharingMode=VK_SHARING_MODE_CONCURRENT;
        buffer.queueFamilyIndexCount=2;
        buffer.pQueueFamilyIndices=families.data();
    }
    check(vkCreateBuffer(f.device,&buffer,nullptr,&f.buffer));
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(f.device,f.buffer,&req);
    VkPhysicalDeviceMemoryProperties mem{};
    vkGetPhysicalDeviceMemoryProperties(gpu,&mem);
    uint32_t index=0;
    const auto flags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    while(index<mem.memoryTypeCount&&(!(req.memoryTypeBits&(1u<<index))||
          (mem.memoryTypes[index].propertyFlags&flags)!=flags))++index;
    if(index==mem.memoryTypeCount)return 77;
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,nullptr,req.size,index};
    check(vkAllocateMemory(f.device,&allocation,nullptr,&f.memory));
    check(vkBindBufferMemory(f.device,f.buffer,f.memory,0));
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    check(vkCreateSemaphore(f.device,&sem,nullptr,&f.semaphore));
    VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    check(vkCreateFence(f.device,&fence,nullptr,&f.fence));

    NativeFrameGraph graph;
    const auto data=graph.importBuffer({f.buffer,8,0,0,false});
    using A=NativeGraphAccess;
    constexpr auto transfer=VK_PIPELINE_STAGE_TRANSFER_BIT;
    constexpr uint32_t pattern=0xab1234cd;
    graph.addPass({"upload",{},{{data,0,4,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,A::Write}}, {},
        [&](auto cmd){vkCmdUpdateBuffer(cmd,f.buffer,0,sizeof(pattern),&pattern);},false,NativeGraphQueue::Transfer});
    graph.addPass({"copy",{},{{data,0,4,transfer,VK_ACCESS_TRANSFER_READ_BIT,A::Read},
        {data,4,4,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,A::Write}}, {},
        [&](auto cmd){const VkBufferCopy region{0,4,4};vkCmdCopyBuffer(cmd,f.buffer,f.buffer,1,&region);}});
    graph.addPass({"publish",{},{{data,4,4,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT,A::Read}}});
    auto plan=graph.compile();
    const auto upload=f.begin(0,dma),consume=f.begin(1,graphics);
    plan.recordTransfers(upload);
    plan.record(consume);
    check(vkEndCommandBuffer(upload));
    check(vkEndCommandBuffer(consume));
    auto submissions=plan.submissions(consume,upload,f.semaphore);
    auto a=submissions.transfer.arguments(),b=submissions.graphics.arguments();
    check(vkQueueSubmit(t,1,&a,VK_NULL_HANDLE));
    check(vkQueueSubmit(g,1,&b,f.fence));
    check(vkWaitForFences(f.device,1,&f.fence,VK_TRUE,5'000'000'000ULL));
    void* ptr=nullptr;
    check(vkMapMemory(f.device,f.memory,0,8,0,&ptr));
    uint32_t result=0;
    std::memcpy(&result,static_cast<char*>(ptr)+4,4);
    vkUnmapMemory(f.device,f.memory);
    if(result!=pattern)throw std::runtime_error("GPU submission returned stale data");
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
