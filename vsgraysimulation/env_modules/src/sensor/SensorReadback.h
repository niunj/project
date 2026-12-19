#pragma once
#include <rocky_env/SensorDevice.h>
#include <VoxelGpuAllocator.h>
#include <span>

namespace rockyenv::sensor {

class SensorSubmission;
class SensorReadback {
public:
    SensorReadback()=default;
    ~SensorReadback();
    SensorReadback(const SensorReadback&)=delete;
    SensorReadback& operator=(const SensorReadback&)=delete;
    struct Source {
        void* destination{};
        VkDeviceSize bytes{},capacity{};
        VkBuffer buffer{};
        VkImage image{};
        VkImageLayout layout{};
        VkImageSubresourceRange range{};
        VkExtent3D extent{};
        VkFormat format{};
    };
    void copy(const SensorDevice&,SensorSubmission&,std::span<const Source>,uint64_t timeout);
private:
    VkCommandBuffer begin(const SensorDevice&,VkDeviceSize);
    VkBuffer buffer() const {return buffer_;}
    const char* data() const {return static_cast<const char*>(allocation_.mapped);}
    static constexpr VkDeviceSize limit=256ull*1024*1024;
    VkDevice device_{};
    VkCommandPool pool_{};
    VkCommandBuffer command_{};
    VkBuffer buffer_{};
    VkDeviceSize capacity_=0;
    vsgraysim::render::VoxelGpuAllocator::Slice allocation_;
};
}
