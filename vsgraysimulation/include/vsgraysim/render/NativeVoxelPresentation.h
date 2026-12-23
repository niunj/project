#pragma once

#include <vsgraysim/render/VulkanPlatform.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace vsgraysim::render {

/** A borrowed linear HDR image from the native renderer's device.
 *  The image needs VK_IMAGE_USAGE_SAMPLED_BIT and a 2D view of color mip 0, layer 0.
 *  It must be owned by the graphics queue family or shared with that family.
 *  Submit the producer's signal before present() when supplying a binary ready semaphore.
 *  The image layout is restored by the end of the presentation graphics submission.
 */
struct NativeVoxelHdrSource {
    VkImage image=VK_NULL_HANDLE;
    VkImageView view=VK_NULL_HANDLE;
    VkExtent2D extent{};
    VkImageLayout layout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    VkPipelineStageFlags stages=VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkAccessFlags access=VK_ACCESS_TRANSFER_READ_BIT;
    float exposure=1.f;
    VkSemaphore ready=VK_NULL_HANDLE;
    // Optional premultiplied display-linear overlay. It shares this extent
    // and must already be in shader-read layout, on the same producer queue.
    VkImageView displayOverlay=VK_NULL_HANDLE;
    bool displayLinear=false; // sRGB image sampled by Vulkan, no second tone map
};

struct NativeVoxelPresentResult {
    VkResult status=VK_NOT_READY;
    // A nonzero serial means the graphics submission borrowed the source and consumed ready.
    uint64_t submissionSerial=0;
    uint64_t generation=0;
    VkExtent2D extent{};
    bool suspended=false;
    uint32_t pendingLightingProbes=0,refreshedLightingProbes=0;
    uint32_t pendingLightingGeometry=0;
    uint32_t pendingGeometryPromotions=0;
    uint32_t solidInstances=0;
    std::vector<std::string> solidFallbackObjects;
    bool geometryStreamingProgress=false;
    // GPU duration of the previous completed scene submission, when sampled.
    std::optional<double> previousGpuMs;
};

// A recorder is owned by one swapchain generation. Its resources retire
// after the last graphics submission, before the generation's render pass.
struct NativeOverlayContext {
    VkPhysicalDevice physical;
    VkDevice device;
    VkQueue queue;
    uint32_t family, imageCount, framesInFlight;
    VkRenderPass pass;
    VkFormat format;
    std::shared_ptr<std::mutex> queueMutex;
};
using NativeOverlayRecorder=std::function<void(VkCommandBuffer,VkExtent2D)>;
using NativeOverlayFactory=std::function<NativeOverlayRecorder(const NativeOverlayContext&)>;

using NativeVoxelPresentCallback=void(*)(void*) noexcept;

/** Converts a native HDR frame into an SDR Vulkan swapchain image.
 *  The owner externally synchronizes use of the borrowed device and queues.
 *  Create the device with VK_KHR_swapchain, and enable swapchainMaintenance1 if
 *  presentFencesEnabled is true. The surface and device must belong to the same instance.
 *  The owner keeps the device alive through destruction of this bridge.
 */
class NativeVoxelPresentation {
public:
    NativeVoxelPresentation(VkDevice,VulkanAdapter,std::shared_ptr<VulkanSurface>,bool presentFencesEnabled=false);
    ~NativeVoxelPresentation();
    NativeVoxelPresentation(const NativeVoxelPresentation&)=delete;
    NativeVoxelPresentation& operator=(const NativeVoxelPresentation&)=delete;

    // requestedExtent is measured in drawable pixels. Zero suspends presentation.
    NativeVoxelPresentResult present(VkExtent2D requestedExtent,const NativeVoxelHdrSource&,
        uint64_t acquireTimeoutNs=0);

    // A zero serial has no source dependency. VK_TIMEOUT preserves the dependency.
    VkResult waitForSource(uint64_t submissionSerial,uint64_t timeoutNs=UINT64_MAX);
    void replaceSurface(std::shared_ptr<VulkanSurface>);
    // Optional platform notifications immediately around vkQueuePresentKHR.
    void setOverlayFactory(NativeOverlayFactory);
    void setPresentationCallbacks(void* context,NativeVoxelPresentCallback before,NativeVoxelPresentCallback after);
    VkExtent2D extent() const;
    VkSurfaceFormatKHR format() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
