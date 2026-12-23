#pragma once

#include <vsgraysim/render/NativeFrameGraph.h>

#include <array>
#include <memory>

namespace vsgraysim::render {

struct NativeTemporalInputs {
    NativeGraphImageId color, motion, depth, objectId;
    VkImage colorImage=VK_NULL_HANDLE;
    VkImageView colorView=VK_NULL_HANDLE, motionView=VK_NULL_HANDLE;
    VkImageView depthView=VK_NULL_HANDLE, objectIdView=VK_NULL_HANDLE;
};

struct NativeTemporalFrame {
    bool allowHistory=true;
    bool compareObjectIds=true;
    // The raster projection's additive viewport offset, in UV units. Supply
    // zero for an unjittered camera. Motion includes the previous raster offset.
    std::array<float,2> currentJitterUv{},previousJitterUv{};
};

// One pair of histories per view. The input color uses the selected HDR
// format and has sampled and transfer-destination usage. Motion, reverse-Z
// depth and R32_UINT object identity have sampled usage. The resolve publishes
// color to the original color attachment and leaves those three inputs intact.
// Resize, reset and descriptor writes are serialized after the preceding GPU
// completion point. Only commit an appended frame that reached completion.
class NativeTemporalResolve {
public:
    static bool supports(VkPhysicalDevice,VkFormat hdrFormat);
    NativeTemporalResolve(VkPhysicalDevice,VkDevice,VkFormat hdrFormat);
    ~NativeTemporalResolve();
    NativeTemporalResolve(const NativeTemporalResolve&)=delete;
    NativeTemporalResolve& operator=(const NativeTemporalResolve&)=delete;

    void resize(VkExtent2D);
    VkImageView nextColorView() const;
    VkImage resolvedImage() const;
    VkImageView resolvedView() const;
    NativeGraphPassId append(NativeFrameGraph&,const NativeTemporalInputs&,
                             NativeGraphPassId after,const NativeTemporalFrame& state,NativeGraphImageId* presentation=nullptr);
    void commit() noexcept;
    void reset() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
