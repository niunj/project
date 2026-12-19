#pragma once

#include "VoxelViewPlan.h"
#include <vsgraysim/render/VoxelOpaqueDraw.h>

namespace vsg { class View; }

namespace vsgraysim::render {

class VoxelOpaquePass final : public vsg::Inherit<vsg::Node,VoxelOpaquePass> {
public:
    using vsg::Node::accept;
    void accept(vsg::RecordTraversal&) const override;
    VoxelOpaqueStats prepare(const VoxelOpaqueScene&,const vsg::View&,uint32_t deviceId);
    uint32_t recordedDraws() const { return recordedDraws_; }
    uint32_t shadowDraws() const { return shadowDraws_; }
    void recordTransparent(vsg::RecordTraversal&) const;
    void recordShadow(vsg::RecordTraversal&,const VoxelOpaqueScene&) const;
private:
    void record(vsg::RecordTraversal&,std::span<const VoxelOpaqueCommand>) const;
    uint32_t viewId_=0;
    mutable uint32_t recordedDraws_=0,shadowDraws_=0;
    DrawMatrix projection_{};
    VoxelDrawBatch batches_;
};

}
