#pragma once

#include "NativePublishedCloudInputs.h"

#include <array>
#include <memory>

namespace vsgraysim::render {

// Low-resolution directional HDR cache at the local sea datum. The renderer
// supplies a fingerprint of the atmospheric and published cloud inputs.
class NativeOceanSky {
public:
    static bool supports(VkPhysicalDevice);

    NativeOceanSky(VkPhysicalDevice,VkDevice);
    ~NativeOceanSky();
    NativeOceanSky(const NativeOceanSky&)=delete;
    NativeOceanSky& operator=(const NativeOceanSky&)=delete;

    void prepare(const VkDescriptorBufferInfo&,const PublishedCloudBindings&,const std::array<uint64_t,2>& fingerprint,const std::array<float,4>& eye);
    bool dirty() const noexcept;
    NativeGraphImage resource() const;
    VkDescriptorImageInfo sampled() const;
    NativeGraphPassId append(NativeFrameGraph&,NativeGraphImageId,NativeGraphBufferId,const PublishedCloudResources&) const;
    void commit() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
