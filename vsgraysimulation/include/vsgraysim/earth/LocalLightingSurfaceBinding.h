#pragma once

#include <vsg/state/DescriptorSet.h>
#include <vsg/state/ImageInfo.h>
#include <atomic>
#include <memory>

namespace vsg { class BindDescriptorSet; class GraphicsPipelineConfigurator; class ShaderSet; class StateGroup; }
namespace rockyenv { struct CloudGpuResources; }

namespace vsgraysim::earth {

// Both terrain and PBR surfaces use this set. Each published descriptor set
// belongs to a single residency generation and is immutable after compilation.
class LocalLightingSurfaceBinding {
public:
    explicit LocalLightingSurfaceBinding(const rockyenv::CloudGpuResources&);
    vsg::ref_ptr<vsg::DescriptorSet> makeSet(const vsg::ImageInfoList&) const;
    const vsg::ImageInfoList& fallbackImages() const {return fallbackImages_;}
    vsg::DescriptorSet* fallback() const {return fallback_;}
    vsg::DescriptorSet* current() const {return current_.load(std::memory_order_acquire);}
    vsg::ref_ptr<vsg::DescriptorSet> publish(vsg::ref_ptr<vsg::DescriptorSet>);

private:
    vsg::ImageInfoList fallbackImages_;
    vsg::Descriptors uniforms_;
    vsg::ref_ptr<vsg::DescriptorSetLayout> layout_;
    vsg::ref_ptr<vsg::DescriptorSet> fallback_,active_;
    std::atomic<vsg::DescriptorSet*> current_{nullptr};
};

void declareLocalLightingSurface(vsg::ShaderSet&);
void assignLocalLightingSurface(vsg::GraphicsPipelineConfigurator&,const rockyenv::CloudGpuResources&);
void bindLocalLightingSurface(vsg::StateGroup&,const rockyenv::CloudGpuResources&);
/// Export the descriptor set actually published for this frame, including
/// the current generation of the local-lighting textures.
const vsg::DescriptorSet* surfaceFrameDescriptor(const vsg::BindDescriptorSet&);

}
