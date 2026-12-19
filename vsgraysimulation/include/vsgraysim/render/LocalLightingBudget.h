#pragma once

#include <vsg/state/ImageInfo.h>
#include <cstdint>
#include <memory>

namespace vsg { class Command; class Device; }

namespace vsgraysim::render {

struct LightingResultUsage {
    uint64_t budgetBytes=0,liveBytes=0,peakBytes=0,viewBytes=0;
    uint64_t admittedBundles=0,deniedBundles=0,releasedBundles=0;
    uint64_t grantedRefreshes=0,deferredRefreshes=0;
    uint64_t evictions=0,acquisitions=0;
    uint32_t priority=0;
    bool visible=false,deviceShared=false;
};

vsg::ref_ptr<vsg::ImageInfo> makeLocalLightingResult(uint32_t width,uint32_t height,uint32_t layers,
                                                   VkImageViewType,VkSamplerAddressMode);

enum class LightingResidencyAction { Keep, Acquire, Release };

class LocalLightingBudget {
public:
    explicit LocalLightingBudget(vsg::Device&);
    ~LocalLightingBudget();

    LocalLightingBudget(const LocalLightingBudget&)=delete;
    LocalLightingBudget& operator=(const LocalLightingBudget&)=delete;

    LightingResidencyAction poll(bool visible,uint32_t priority,bool wanted,uint64_t bytes,bool resident);
    static uint64_t measure(vsg::Device&,const vsg::ImageInfoList&);
    vsg::ref_ptr<vsg::Command> allocate(vsg::Device&,const vsg::ImageInfoList&,uint64_t bytes);
    bool refresh(bool visible,uint32_t priority,bool needed);
    LightingResultUsage usage() const;

private:
    struct Lease;
    class Allocation;
    std::shared_ptr<Lease> lease_;
};

}
