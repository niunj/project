/// @file TrajectoryFeature.cpp
/// @brief 航迹线特性实现 (见 TrajectoryFeature.h)。
#include "TrajectoryFeature.h"

#include "FeatureRegistry.h"
#include "ViewportContext.h"
#include "ViewportKit.h"

#include <vsg/nodes/Group.h>
#include <vsg/nodes/StateGroup.h>

#include <algorithm>
#include <cmath>

namespace vsgraysim { namespace viewport3d {

namespace {
/// 航迹线统一样式: 线宽 2, 负深度偏移避免被地形/模型遮挡。
const gui::ViewportKit::LineStyle kTrackLineStyle{2.0f, true};
}

void TrajectoryFeature::onDetach(ViewportContext& ctx)
{
    if (root_) ctx.removeFromWorld(root_);
    root_ = {};
    compatibilityChanged_=true;
}

void TrajectoryFeature::onFrame(ViewportContext& ctx,const FrameTick&)
{
    if(!compatibilityChanged_)return;
    if(!root_) {
        const auto content=ctx.contentRoot();
        if(!content)return;
        root_=vsg::Group::create();
        content->addChild(root_);
    }
    root_->children.clear();
    for(const auto& track:authoredTracks_) {
        if(track.points.size()<2)continue;
        std::vector<vsg::vec3> points;
        points.reserve((track.points.size()-1)*2);
        for(size_t i=1;i<track.points.size();++i) {
            const auto& a=track.points[i-1].pos;
            const auto& b=track.points[i].pos;
            points.emplace_back(float(a[0]),float(a[1]),float(a[2]));
            points.emplace_back(float(b[0]),float(b[1]),float(b[2]));
        }
        if(auto node=gui::ViewportKit::makeLineSegments(points,track.color,kTrackLineStyle))root_->addChild(node);
    }
    compatibilityChanged_=false;
    ctx.requestCompile();
}

void TrajectoryFeature::setTracks(const std::vector<Track>& tracks)
{
    authoredTracks_=tracks;
    compatibilityChanged_=true;
    std::vector<render::NativeVoxelOverlayLine> lines;
    const auto narrow=[](const Waypoint& point) {
        return std::array<float,3>{float(point.pos[0]),float(point.pos[1]),float(point.pos[2])};
    };
    const auto linear=[](float channel) {
        return channel<=.04045f?channel/12.92f:std::pow((channel+.055f)/1.055f,2.4f);
    };
    for (const auto& tr : tracks) {
        if (tr.points.size() < 2) continue;
        const std::array color{linear(tr.color.redF()),linear(tr.color.greenF()),linear(tr.color.blueF()),tr.color.alphaF()};
        for (size_t i = 1; i < tr.points.size(); ++i) {
            const auto a=narrow(tr.points[i-1]),b=narrow(tr.points[i]);
            const auto finite=[](const auto& p){return std::all_of(p.begin(),p.end(),[](float x){return std::isfinite(x);});};
            if(!finite(a)||!finite(b)||a==b)continue;
            lines.push_back({a,b,color,2.f});
            if(lines.size()>=render::maxNativeVoxelOverlayLines/4)break;
        }
        if(lines.size()>=render::maxNativeVoxelOverlayLines/4)break;
    }
    if(lines!=nativeLines_) {
        nativeLines_=std::move(lines);
        ++nativeRevision_;
    }
}

void TrajectoryFeature::clear()
{
    setTracks({});
}

void TrajectoryFeature::appendNativeLines(std::vector<render::NativeVoxelOverlayLine>& lines) const
{
    if(!enabled_)return;
    const auto budget=render::maxNativeVoxelOverlayLines*3/4;
    if(lines.size()>=budget)return;
    const auto count=std::min(nativeLines_.size(),budget-lines.size());
    lines.insert(lines.end(),nativeLines_.begin(),nativeLines_.begin()+count);
}

VSGVP_REGISTER_FEATURE(TrajectoryFeature);

}} // namespace vsgraysim::viewport3d
