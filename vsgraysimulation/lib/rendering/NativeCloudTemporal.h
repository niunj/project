#pragma once

#include <vsgraysim/render/NativeFrameGraph.h>
#include "NativePublishedCloudInputs.h"
#include <array>
#include <memory>

namespace vsgraysim::render {

struct NativeCloudTemporalInputs {
    NativeGraphImageId color,depth;
    PublishedCloudResources local;
    VkBuffer counters;
    VkImageView colorView=VK_NULL_HANDLE,depthView=VK_NULL_HANDLE;
};

struct NativeCloudFlash {
    std::array<float,16> inverseClip{};
    std::array<float,4> lower{},upper{},eyeAndExtinction{};
};

// Owns the cloud-only premultiplied HDR and depth history. The cloud raster
// pass outputs reprojection coordinates for the dominant volume on each ray.
// A completed history can only be consumed after the render fence retires.
class NativeCloudTemporal {
public:
    static bool supports(VkPhysicalDevice,VkFormat hdr);
    NativeCloudTemporal(VkPhysicalDevice,VkDevice,VkFormat hdr);
    ~NativeCloudTemporal();
    NativeCloudTemporal(const NativeCloudTemporal&)=delete;
    NativeCloudTemporal& operator=(const NativeCloudTemporal&)=delete;

    // Only for sibling cameras ordered on the same renderer graphics queue.
    void shareTransientPool(const NativeCloudTemporal& sibling);
    VkRenderPass tracePass() const;
    VkFramebuffer traceTarget(bool guide=false) const;
    VkExtent2D guideExtent() const;
    uint32_t guideStride() const;
    std::array<VkDescriptorImageInfo,2> guideTextures() const;
    uint32_t transportCapacity(uint64_t budget) const;
    uint64_t transportBytes() const;
    struct TransportKeys {
        std::array<std::array<uint64_t,2>,64> slots{};
        uint32_t count=0;
    };
    void prepareTransport(const VkDescriptorBufferInfo&,const TransportKeys&);
    static constexpr uint32_t queueHeaderBytes=48;
    uint32_t dirtyTransportSlots() const;
    void buildQueuePipelines();
    void prepareQueue(VkDescriptorBufferInfo globals,const PublishedCloudBindings&,VkDescriptorBufferInfo queue);
    VkDescriptorImageInfo transportTexture() const;
    void resize(VkExtent2D);
    bool hasHistory() const;
    void commit() noexcept;
    void reset() noexcept;

    NativeGraphPassId append(NativeFrameGraph&,const NativeCloudTemporalInputs&,NativeGraphPassId after,
        std::span<const NativeGraphBufferUse> draws,bool allowHistory,bool packed,uint32_t parity,
        const NativeCloudFlash&,bool guided,std::function<void(bool guide)> trace);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
