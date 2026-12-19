#pragma once

#include <vsgraysim/render/NativeFrameGraph.h>
#include <vsgraysim/render/NativeVoxelScene.h>

#include <memory>

namespace vsgraysim::render {

struct NativeScreenLightingInputs {
    NativeGraphImageId color,depth,normal,diffuseResponse,indirectFallback,specularFallback;
    NativeGraphImageId scratch;
    VkImage scratchImage;
    VkImageView scratchView;
    VkImage colorImage=VK_NULL_HANDLE;
    VkImageView colorView=VK_NULL_HANDLE,depthView=VK_NULL_HANDLE,normalView=VK_NULL_HANDLE;
    VkImageView diffuseResponseView=VK_NULL_HANDLE,indirectFallbackView=VK_NULL_HANDLE,specularFallbackView=VK_NULL_HANDLE;
};

struct NativeScreenLightingFrame {
    NativeMatrix clipFromWorld,worldFromClip;
    NativeVec3 eye;
    float giRangeM=14.f,reflectionRangeM=100.f;
    NativeVoxelLayer layer=NativeVoxelLayer::Combined;
    std::array<float,4> sun{}, incident{};
};

// Uses the opaque scene's linear HDR and physically separated receiver terms.
// RGBA16F auxiliary inputs are world normal + roughness; diffuse response +
// specular response R; indirect fallback + specular response G; specular
// fallback + specular response B. A zero normal marks sky or unsupported pixels.
// Each response and fallback is already weighted by view-air transmittance.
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
    void commit() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
