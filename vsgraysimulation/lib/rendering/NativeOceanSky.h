#pragma once

#include "NativePublishedCloudInputs.h"

#include <array>
#include <memory>

namespace vsgraysim::render {

// Low-resolution directional HDR cache at the local sea datum. The renderer
// supplies the device-shared image, retained by the submitting frame.
class NativeOceanSky {
public:
    static bool supports(VkPhysicalDevice);

    NativeOceanSky(VkPhysicalDevice,VkDevice);
    ~NativeOceanSky();
    NativeOceanSky(const NativeOceanSky&)=delete;
    NativeOceanSky& operator=(const NativeOceanSky&)=delete;

    void prepare(const VkDescriptorBufferInfo&,const PublishedCloudBindings&,VkImageView,bool needsCompute);
    VkDescriptorImageInfo sampled() const;
    NativeGraphPass producer(NativeGraphImageId,NativeGraphBufferId,const PublishedCloudResources&) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
