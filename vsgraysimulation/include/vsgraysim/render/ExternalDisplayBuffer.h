#pragma once
#include <vulkan/vulkan.h>
#include <array>
#include <memory>

namespace vsgraysim::render {
class VoxelDeviceContext;

// Persistent linear RGBA8 surface shared with one external reader. The
// descriptors are borrowed for SCM_RIGHTS. Never share an allocator slab.
class ExternalDisplayBuffer {
public:
    static std::shared_ptr<ExternalDisplayBuffer> create(std::shared_ptr<VoxelDeviceContext>,
                                                        VkPhysicalDevice,VkExtent2D);
    ~ExternalDisplayBuffer();
    ExternalDisplayBuffer(const ExternalDisplayBuffer&)=delete;
    VkDevice device() const;
    VkBuffer buffer() const {return buffer_;}
    VkDeviceSize bytes() const {return bytes_;}
    VkDeviceSize allocation() const {return allocation_;}
    const auto& descriptors() const {return descriptors_;}
    VkSemaphore ready() const {return ready_;}
    VkSemaphore returned() const {return reused_?returned_:VK_NULL_HANDLE;}
    void acquire(VkCommandBuffer) const;
    void release(VkCommandBuffer) const;
    void submitted() {reused_=true;}
private:
    friend class GpuPageExchange;
    friend class SharedViewportSender;
    static std::shared_ptr<ExternalDisplayBuffer> allocate(std::shared_ptr<VoxelDeviceContext>,
                                                           VkDeviceSize,VkBufferUsageFlags);
    ExternalDisplayBuffer()=default;
    std::shared_ptr<void> accounting_;
    uint32_t typeIndex_=0;
    std::shared_ptr<VoxelDeviceContext> context_;
    VkBuffer buffer_{};
    VkDeviceMemory memory_{};
    VkSemaphore ready_{},returned_{};
    VkDeviceSize bytes_{},allocation_{};
    std::array<int,3> descriptors_{-1,-1,-1};
    bool reused_=false;
};
}
