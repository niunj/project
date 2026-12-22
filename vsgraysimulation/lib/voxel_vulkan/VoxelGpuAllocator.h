#pragma once
#include <vulkan/vulkan.h>
#include <memory>

namespace vsgraysim::render {

class VoxelGpuAllocator {
public:
    struct Stats {
        VkDeviceSize liveBytes=0,reservedBytes=0,peakReservedBytes=0,localReservedBytes=0;
        uint32_t blocks=0,allocations=0;
        VkDeviceSize exportedBytes=0,importedBytes=0;
    };
    struct Budget {
        VkDeviceSize working=0,retention=0;
        bool pressure=false;
        VkDeviceSize globalBytes=0,globalLimit=0;
        uint32_t members=1;
    };
    struct Slice {
        VkDeviceMemory memory{};
        VkDeviceSize offset=0,size=0;
        void* mapped=nullptr;
        bool coherent=false;
        std::shared_ptr<void> lease;
        VkMappedMemoryRange range() const {
            return {VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,nullptr,memory,offset,size};
        }
    };
    VoxelGpuAllocator(VkPhysicalDevice,VkDevice);
    ~VoxelGpuAllocator();
    VoxelGpuAllocator(const VoxelGpuAllocator&)=delete;
    static Slice bindBuffer(VkDevice,VkBuffer,uint32_t type,bool map);
    static Slice bindAddressBuffer(VkDevice,VkBuffer,uint32_t type,bool map);
    static Slice bindImage(VkDevice,VkImage,uint32_t type);
    Stats stats() const;
    // External allocations have a dedicated lifetime. Count imports
    // separately so a received FD is never treated as a second allocation.
    std::shared_ptr<void> trackExternal(VkDeviceSize bytes,bool imported);
    // Unlike a staging buffer this allocation outlives its exporter.
    // Pass the returned lease FD alongside the external memory FD.
    int sharedImageCreditFd(VkDeviceSize bytes) const;
    static Budget planBudget(VkDeviceSize heap,VkDeviceSize reserved,VkDeviceSize headroom,uint32_t clients);
    static Budget planResidency(Budget perView,VkDeviceSize bytes,VkDeviceSize limit,
                                uint32_t members,uint32_t views,VkDeviceSize driverHeadroom);
    Budget budget(uint32_t clients) const;
    VkDeviceSize pageBudget(uint32_t clients,VkDeviceSize* returnCache=nullptr) const;
    struct State;
private:
    std::shared_ptr<State> state;
};
}
