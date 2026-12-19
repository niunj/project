#pragma once

#include <vulkan/vulkan.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace vsgraysim::render {

// A batch owns the scopes and image ranges. The backend records it outside
// render passes on the same graphics queue as the producers and consumers.
struct ImageBarrierBatch {
    VkPipelineStageFlags sourceStages=0, targetStages=0;
    std::vector<VkImageMemoryBarrier> images;
    void record(VkCommandBuffer) const;
};

struct OpaqueImageBindings {
    VkImage rasterColor, rasterDepth, opaqueColor, opaqueDepth, depthPyramid;
    uint32_t pyramidMips;
    VkImage wetSurface=VK_NULL_HANDLE;
};

struct OpaqueImagePlan {
    ImageBarrierBatch beforeExport, afterExport;
    ImageBarrierBatch beforeReduction;
    std::vector<ImageBarrierBatch> beforeMip;
    ImageBarrierBatch beforeReflection,beforeReflectionCopy;
    ImageBarrierBatch beforeTransparent;
};

struct OpaqueImagePlans {
    OpaqueImagePlan first, subsequent;
};

constexpr VkImageLayout opaqueColorReadLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
constexpr VkImageLayout opaqueDepthReadLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
constexpr VkImageLayout pyramidLayout=VK_IMAGE_LAYOUT_GENERAL;

// Compiled once per image generation. The subsequent plan starts from the
// final tracked state of the first use, including earlier frames' readers.
OpaqueImagePlans compileOpaqueImagePlans(const OpaqueImageBindings&);

// Each slot stores incident HDR radiance and receiver/hit geometry. Dispatch
// writes one slot and simultaneously samples the other.
constexpr VkImageLayout reflectionHistoryLayout=VK_IMAGE_LAYOUT_GENERAL;
struct ReflectionHistoryPlans {
    std::array<ImageBarrierBatch,2> first, reuse;
};
ReflectionHistoryPlans compileReflectionHistoryPlans(const std::array<std::array<VkImage,2>,2>&);

constexpr VkImageLayout temporalAttachmentLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
constexpr VkImageLayout temporalReadLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

struct TemporalImageBindings {
    VkImage sceneColor,sceneDepth,motion;
    std::array<VkImage,2> history;
    VkImage historyWeight;
};

struct TemporalImagePlan {
    ImageBarrierBatch beforeMotion, beforeResolve, afterResolve;
};

struct TemporalImagePlans {
    // Indexed by the frame plan's write slot. Both slots end in shader-read
    // layout, while the first-use read slot has no valid history yet.
    std::array<TemporalImagePlan,2> first, subsequent;
};

TemporalImagePlans compileTemporalImagePlans(const TemporalImageBindings&);

constexpr VkImageLayout outputAttachmentLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

enum class OutputImageState { New, Attachment, ReadbackSource, Presented, Count };

struct OutputImagePlans {
    std::array<ImageBarrierBatch,std::size_t(OutputImageState::Count)> beforeDraw;
    ImageBarrierBatch beforeCopy;
    std::array<ImageBarrierBatch,2> beforePresent; // indexed by whether the image was copied

    void copyToHost(VkCommandBuffer, VkImage source, VkBuffer target, VkExtent2D) const;
};

// A swapchain image starts drawing after the image-available semaphore wait.
// An offscreen image uses zero acquire stages and stays on the graphics queue.
OutputImagePlans compileOutputImagePlans(VkImage, VkPipelineStageFlags acquireStages);

constexpr VkImageLayout outputDepthLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

struct OutputAttachmentBinding {
    VkImage image;
    VkImageAspectFlags aspect;
};

struct OutputAttachmentPlans {
    ImageBarrierBatch first, reuse;
};

// All output scratch images stay on the graphics queue. A reused image waits
// for the previous draw even when its contents are discarded by this frame.
OutputAttachmentPlans compileOutputAttachmentPlans(std::span<const OutputAttachmentBinding>);

struct ShadowLayerPlan {
    ImageBarrierBatch beforeDraw, afterDraw;
};

struct ShadowImagePlan {
    ImageBarrierBatch initialize;
    std::vector<ShadowLayerPlan> layers;
};

ShadowImagePlan compileShadowImagePlan(VkImage, uint32_t layers);

struct LightingImageBinding {
    VkImage scratch, published;
    VkExtent3D extent;
    uint32_t layers;
};

struct LightingImagePlan {
    ImageBarrierBatch firstCompute, reuseCompute, beforeFilter, beforePublish, afterPublish;
    void publish(VkCommandBuffer,std::span<const LightingImageBinding>) const;
};

LightingImagePlan compileLightingImagePlan(std::span<const LightingImageBinding>,bool filter);

}
