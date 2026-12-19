#pragma once

#include "NativePublishedCloudInputs.h"

#include <array>
#include <memory>

namespace vsgraysim::render {

// Four cumulative solar transmittances at increasing cloud altitudes evaluated from a local chart reference
// plane. A receiver projects along the sun ray onto the same plane before
// sampling, so slopes and elevation do not move the shadow with the camera.
class NativeCloudShadow {
public:
    // Two tiled squares in one sampled image. The shader infers the
    // inner square from height minus width. Both origins snap to texels.
    static constexpr uint32_t resolution=320, localResolution=256;
    static_assert(localResolution<=resolution&&resolution%8==0&&localResolution%8==0);
    static bool supports(VkPhysicalDevice);

    NativeCloudShadow(VkPhysicalDevice,VkDevice);
    ~NativeCloudShadow();
    NativeCloudShadow(const NativeCloudShadow&)=delete;
    NativeCloudShadow& operator=(const NativeCloudShadow&)=delete;

    // Import previous shader reads when retaining any of the chart.
    // Phase 0 refreshes the entire atlas. Phases 1..4 select disjoint
    // 8x8 tiles in a 2x2 repeating pattern on both cascades. Phases 5 and 6
    // refresh complementary checkerboards for faster evolving clouds.
    NativeGraphImage resource() const;
    VkDescriptorImageInfo sampled() const;

    // Update the compute binding only after previous uses of the frame buffer
    // and the compute descriptor set have completed.
    void prepare(const VkDescriptorBufferInfo&,const PublishedCloudBindings&);

    // window = (minimum X, minimum Z, square span, reference Y), in metres.
    // A zero span disables marching and writes unit transmittance.
    NativeGraphPassId append(NativeFrameGraph&,NativeGraphImageId,NativeGraphBufferId,const PublishedCloudResources&,
        const std::array<float,4>& window,uint32_t phase) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
