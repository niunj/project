#pragma once

#include <vsgraysim/render/VulkanFrameSubmission.h>

#include <vsgraysim/compute/Recipe.h>
#include <array>
#include <utility>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <vector>

namespace vsgraysim::render {

struct NativeGraphPoolId {uint32_t value=UINT32_MAX;};
struct NativeGraphImageId {uint32_t value=UINT32_MAX;};
struct NativeGraphBufferId {uint32_t value=UINT32_MAX;};
struct NativeGraphPassId {uint32_t value=UINT32_MAX;};

enum class NativeGraphAccess : uint8_t {Read,Write,ReadWrite};

struct NativeGraphImage {
    VkImage image=VK_NULL_HANDLE;
    VkImageSubresourceRange range{};
    VkImageLayout layout=VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags stages=0;
    VkAccessFlags access=0;
};

struct NativeGraphBuffer {
    VkBuffer buffer=VK_NULL_HANDLE;
    VkDeviceSize size=0;
    VkPipelineStageFlags stages=0;
    VkAccessFlags access=0;
    bool initialized=true;
};

struct NativeGraphImageUse {
    NativeGraphImageId image;
    // An empty range selects the whole bounded import.
    VkImageSubresourceRange range{};
    VkPipelineStageFlags stages=0;
    VkAccessFlags access=0;
    VkImageLayout layout=VK_IMAGE_LAYOUT_UNDEFINED;
    NativeGraphAccess mode=NativeGraphAccess::Read;
    // For a render pass that performs implicit transitions, layout is its
    // initial layout and finalLayout is the layout after the callback. An
    // undefined initial layout is only valid for a write with a final layout.
    VkImageLayout finalLayout=VK_IMAGE_LAYOUT_UNDEFINED;
};

struct NativeGraphBufferUse {
    NativeGraphBufferId buffer;
    VkDeviceSize offset=0,size=VK_WHOLE_SIZE;
    VkPipelineStageFlags stages=0;
    VkAccessFlags access=0;
    NativeGraphAccess mode=NativeGraphAccess::Read;
};

// One optional transfer batch feeds the graphics/compute submission.
// Resources crossing queue families must be created with concurrent sharing.
enum class NativeGraphQueue : uint8_t { Graphics, Transfer };

struct NativeGraphPass {
    std::string name;
    std::vector<NativeGraphImageUse> images;
    std::vector<NativeGraphBufferUse> buffers;
    std::vector<NativeGraphPassId> after;
    std::function<void(VkCommandBuffer)> commands;
    // Opt in only for pure producers. Present, publication and history writes
    // are roots even when their consumers execute in a later frame.
    bool discardable=false;
    NativeGraphQueue queue=NativeGraphQueue::Graphics;
};

struct NativeGraphResourceVersion {
    NativeGraphImageId image;
    NativeGraphBufferId buffer;
    VkImageSubresourceRange range{};
    VkDeviceSize offset=0,size=0;
    uint64_t consumed=0,produced=0;
};

struct NativeGraphPassPlan {
    NativeGraphPassId id;
    std::string name;
    std::vector<NativeGraphPassId> dependencies;
    std::vector<NativeGraphResourceVersion> versions;
    VkPipelineStageFlags sourceStages=0,targetStages=0;
    std::vector<VkMemoryBarrier> memoryBarriers;
    std::vector<VkImageMemoryBarrier> imageBarriers;
    std::vector<VkBufferMemoryBarrier> bufferBarriers;
    std::function<void(VkCommandBuffer)> commands;
};

struct NativeGraphSubmissions {
    VulkanFrameSubmission transfer,graphics;
};

class NativeFramePlan {
public:
    uint32_t culledPasses() const {return culled_;}
    std::span<const NativeGraphPassPlan> passes() const {return passes_;}
    std::span<const NativeGraphPassPlan> transfers() const {return transfers_;}
    VkPipelineStageFlags transferWaitStages() const {return waitStages_;}
    // Only the queue executor owns the command buffers and completion fence.
    NativeGraphSubmissions submissions(VkCommandBuffer graphics,VkCommandBuffer transfer,VkSemaphore ready) const;
    VkImage physicalImage(NativeGraphImageId id) const {return resolved_.at(id.value);}
    uint32_t reusedImages() const noexcept {return reused_;}
    void recordTransfers(VkCommandBuffer) const;
    // If provided, record one completion timestamp per pass in execution order.
    // The caller owns the pool and resets the required range before recording.
    void record(VkCommandBuffer,VkQueryPool completionTimestamps=VK_NULL_HANDLE,uint32_t firstQuery=0) const;
private:
    friend class NativeFrameGraph;
    friend class NativeFramePlanCache;
    uint32_t culled_=0,reused_=0;
    std::vector<VkImage> resolved_;
    VkPipelineStageFlags waitStages_=0;
    std::vector<NativeGraphPassPlan> passes_,transfers_;
};

// Vulkan pass graph with an optional upload queue. The order of use declarations defines
// logical versions of overlapping subresources. Explicit dependencies and
// resource hazards order callbacks independently of host or scene traversal.
// Imported handles stay owned by the caller for the lifetime of the submission.
class NativeFrameGraph {
public:
    // Each pool is an explicit compatibility class (identical format,
    // extent, samples, usage and subresources). Storage is caller-owned.
    // Logical images start undefined and cannot escape this graphics batch.
    NativeGraphPoolId transientPool(std::span<const NativeGraphImage>);
    NativeGraphImageId transientImage(NativeGraphPoolId);
    NativeGraphImageId importImage(NativeGraphImage);
    // A requested product is a publication root. An already published image
    // needs no producer. Subsequent consumers must keep it shader-readable.
    NativeGraphImageId computedImage(const compute::Key&,NativeGraphImage,
        const std::function<NativeGraphPass(NativeGraphImageId)>&);
    NativeGraphBufferId importBuffer(NativeGraphBuffer);
    NativeGraphPassId addPass(NativeGraphPass);
    NativeFramePlan compile() const;
private:
    friend class NativeFramePlanCache;
    struct Pool {uint32_t first,count;};
    std::vector<Pool> pools_;
    std::vector<std::pair<uint32_t,uint32_t>> temporaries_;
    std::map<std::string,NativeGraphImageId> products_;
    std::vector<NativeGraphImage> images_;
    std::vector<NativeGraphBuffer> buffers_;
    std::vector<NativeGraphPass> passes_;
};

// Renderer-owned. Only dependency and barrier templates survive a frame.
// No descriptor, command callback or resource lease is retained.
class NativeFramePlanCache {
public:
    NativeFramePlan compile(const NativeFrameGraph&);
    bool hit() const noexcept {return hit_;}
private:
    struct Entry {
        std::vector<uint64_t> key;
        NativeFramePlan plan;
        std::vector<uint32_t> images,buffers;
    };
    std::array<Entry,2> entries_;
    std::vector<uint64_t> key_;
    std::array<std::vector<uint64_t>,2> recent_;
    unsigned admission_=0;
    unsigned next_=0;
    bool hit_=false;
};

}
