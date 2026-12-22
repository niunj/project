#pragma once

#include <vsgraysim/render/NativeFrameGraph.h>
#include <vsgraysim/render/NativeVoxelScene.h>

#include <memory>
#include <span>

namespace vsgraysim::render {

struct NativeScreenLightingInputs {
    NativeGraphImageId color,depth,normal,diffuseResponse,indirectFallback,specularFallback;
    NativeGraphImageId motion,objectId;
    VkImageView motionView,objectIdView;
    NativeGraphImageId scratch;
    VkImage scratchImage;
    VkImageView scratchView;
    VkImage colorImage=VK_NULL_HANDLE;
    VkImageView colorView=VK_NULL_HANDLE,depthView=VK_NULL_HANDLE,normalView=VK_NULL_HANDLE;
    VkImageView diffuseResponseView=VK_NULL_HANDLE,indirectFallbackView=VK_NULL_HANDLE,specularFallbackView=VK_NULL_HANDLE;
    NativeGraphImageId solar;
    VkImageView solarView=VK_NULL_HANDLE;
};

struct NativeScreenLightingFrame {
    NativeMatrix clipFromWorld,worldFromClip;
    NativeVec3 eye;
    float giRangeM=14.f,reflectionRangeM=100.f;
    NativeVoxelLayer layer=NativeVoxelLayer::Combined;
    std::array<float,4> sun{}, incident{};
    uint64_t viewKey=0;
    bool allowHistory=false;
    std::array<uint32_t,4> lampInfo{};
    std::array<std::array<std::array<float,4>,2>,NativeVoxelView::maxPointLights> lamps{};
    std::array<float,4> sky{};
    std::span<const NativeRadiancePatch> patches{};
};

// Uses the opaque scene's linear HDR and physically separated receiver terms.
// RGBA16F auxiliary inputs are world normal + roughness; diffuse response +
// specular response R; indirect fallback + specular response G; specular
// fallback + specular response B. A zero normal marks sky or unsupported pixels.
// Each response and fallback is already weighted by view-air transmittance.
// abs(w)>=4 marks a resolved external surface. Its separate integer attachment
// carries the material closure and incident solar flux (see native_voxel_deferred.glsl).
// Previous-sector data is local to the most recent view key only.
// After the preceding frame completes, resize to the current depth attachment
// and append before temporal resolve and transparent media. Commit only after
// an appended frame has completed on the device.
class NativeScreenLighting {
public:
    static bool supports(VkPhysicalDevice,VkFormat hdrFormat);
    NativeScreenLighting(VkPhysicalDevice,VkDevice,VkFormat hdrFormat);
    ~NativeScreenLighting();
    NativeScreenLighting(const NativeScreenLighting&)=delete;
    NativeScreenLighting& operator=(const NativeScreenLighting&)=delete;

    void resize(VkExtent2D,VkImageView opaqueDepth);
    NativeGraphPassId append(NativeFrameGraph&,const NativeScreenLightingInputs&,
                             NativeGraphPassId after,const NativeScreenLightingFrame&);
    bool priorBound() const noexcept;
    uint32_t worldPatchCount() const noexcept;
    void commit() noexcept;
    void invalidate() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
