#pragma once
#include <vsgraysim/render/SceneFrameExecutor.h>

#include <vsg/state/ImageInfo.h>
#include <functional>
#include <utility>

namespace vsg { class Commands; class Command; class Switch; }

namespace vsgraysim::render {

struct LightingFrameContext {
    vsg::Device& device;
    SceneFrameExecutor& viewer;
    vsg::View* view;
    std::function<void(vsg::ref_ptr<vsg::Object>,uint64_t)> retire;
};

struct LightingAttachmentUsage {
    uint64_t liveBytes=0,peakBytes=0,allocatedImages=0,releasedImages=0;
};

LightingAttachmentUsage localLightingAttachmentUsage(vsg::Device&);

// The compute writers use versioned scratch. Surface shaders keep their
// published image descriptors throughout the life of the viewport.
class LocalLightingAttachments {
public:
    using Encode=std::function<vsg::ref_ptr<vsg::Commands>(const vsg::ImageInfoList&,vsg::ref_ptr<vsg::Command>)>;
    explicit LocalLightingAttachments(LightingFrameContext context):context_(std::move(context)) {}
    void dispatch(vsg::Switch&,uint64_t,const vsg::ImageInfoList&,const Encode&);
    void reset(vsg::Switch&);
    uint64_t revision() const {return revision_;}

private:
    LightingFrameContext context_;
    vsg::ref_ptr<vsg::Group> work_;
    uint64_t revision_=0;
};
}
