#pragma once

#include <vsgraysim/render/NativeFrameGraph.h>
#include <array>
#include <vsgraysim/water_runtime/Propagation.h>
#include <memory>

namespace vsgraysim::render {

class NativeOceanWakeField {
public:
    static bool supports(VkPhysicalDevice);
    NativeOceanWakeField(VkPhysicalDevice,VkDevice);
    ~NativeOceanWakeField();
    NativeOceanWakeField(const NativeOceanWakeField&)=delete;
    NativeOceanWakeField& operator=(const NativeOceanWakeField&)=delete;

    void prepare(const VkDescriptorBufferInfo&,std::array<uint64_t,2> fingerprint,const water::SurfaceClock&);
    VkDescriptorImageInfo breakers() const;
    VkDescriptorImageInfo rollerVolume() const;
    uint32_t stepCount() const noexcept;
    void invalidate() noexcept;
    bool dirty() const noexcept;
    NativeGraphImage resource() const;
    VkDescriptorImageInfo sampled() const;
    NativeGraphImageId append(NativeFrameGraph&,NativeGraphImageId,NativeGraphBufferId,NativeGraphImageId& volume) const;
    void commit() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
