#pragma once
#include <VoxelGpuAllocator.h>
#include <rocky_env/SensorDevice.h>

namespace rockyenv::sensor {
// A strong device lease precedes allocation and handle destruction.
class SensorAllocation {
public:
    explicit SensorAllocation(SensorDevicePtr host):owner_(std::move(host)){}
    SensorAllocation(const SensorAllocation&)=delete;
    ~SensorAllocation();
    void storage(VkDeviceSize,bool mapped=false,VkBufferUsageFlags extraUsage=0);
    void target(VkExtent2D,VkFormat,VkImageUsageFlags,VkImageAspectFlags,uint32_t layers=1,bool array=false);
    VkBuffer buffer() const {return buffer_;}
    VkImage image() const {return image_;}
    VkImageView view() const {return view_;}
    void* mapped() const {return memory_.mapped;}
    static constexpr VkBufferUsageFlags storageUsage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
private:
    SensorDevicePtr owner_;
    vsgraysim::render::VoxelGpuAllocator::Slice memory_;
    VkBuffer buffer_{};
    VkImage image_{};
    VkImageView view_{};
};
}
