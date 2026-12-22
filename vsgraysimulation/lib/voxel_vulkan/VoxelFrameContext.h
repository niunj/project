#pragma once
#include <vulkan/vulkan.h>
#include <functional>
#include <vector>

namespace vsgraysim::render {

// A slot becomes writable only after its fence. Shared device-only history
// lives on the ordered graphics/compute queue. CPU writes need separate slots.
class VoxelFrameContext {
public:
    static constexpr uint32_t count=2;
    VoxelFrameContext()=default;
    VoxelFrameContext(const VoxelFrameContext&)=delete;
    ~VoxelFrameContext();
    void initialize(VkDevice,uint32_t family,uint32_t transferFamily=VK_QUEUE_FAMILY_IGNORED,bool timeline=false);
    // Borrowed storage for one immediate submission. Binary display and
    // encoder semaphores keep value 0 in a mixed batch.
    struct QueueValues {
        VkTimelineSemaphoreSubmitInfo info{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        std::vector<uint64_t> waits,signals;
        VkSubmitInfo bind(VkSubmitInfo,const VoxelFrameContext&);
    };
    uint64_t queueEpoch=0;
    bool timelineEnabled=false;
    void initializeCompute(uint32_t family);
    VkCommandPool computePool{};
    VkCommandBuffer computeCommand{};
    VkSemaphore computeReady{};
    VkCommandPool transferPool{};
    VkCommandBuffer transferCommand{};
    VkSemaphore transferReady{};
    VkResult wait(uint64_t timeout=UINT64_MAX);
    void submitted(){active=true;}
    void orderHistory() const;
    VkCommandPool commands{};
    VkCommandBuffer command{};
    VkFence fence{};
    VkQueryPool timestamps{};
    VkDescriptorPool descriptorPool{};
    uint32_t timestampCapacity=0,materialCapacity=0;
    uint64_t presentationSerial=0;
    class Recording {
    public:
        Recording(uint32_t index,VoxelFrameContext* last);
        ~Recording();
        Recording(const Recording&)=delete;
    private:
        uint32_t saved;
        VoxelFrameContext* previous;
    };
    static uint32_t slot(){return index;}
    // Destruction while preparing N+1 belongs to N's fence. During
    // publication, retire against N+1 (including pool-to-pool copies).
    static void retire(VkDevice device,std::function<void()> release) {
        if(last&&last->device==device&&last->active)last->retired.push_back(std::move(release));
        else release();
    }
private:
    static thread_local uint32_t index;
    static thread_local VoxelFrameContext* last;
    VkDevice device{};
    bool active=false;
    std::vector<std::function<void()>> retired;
};
}
