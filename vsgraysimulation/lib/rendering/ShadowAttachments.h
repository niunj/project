#pragma once

#include <vsgraysim/render/FrameImagePlan.h>
#include <vsg/core/Inherit.h>
#include <vsg/state/Image.h>

namespace vsg {
class Context;
class CommandBuffer;
class ViewDependentState;
}

namespace vsgraysim::render {

class ShadowAttachments : public vsg::Inherit<vsg::Object,ShadowAttachments> {
public:
    ShadowAttachments(vsg::Image&,vsg::Device&);
    void bind(vsg::ViewDependentState&,vsg::Context&);
    void initialize(vsg::CommandBuffer&) const;
    void unbind(vsg::ViewDependentState&) const;
    uint64_t lastUse=0;

private:
    vsg::ref_ptr<vsg::Image> atlas_;
    ImageBarrierBatch initialize_;
};

}
