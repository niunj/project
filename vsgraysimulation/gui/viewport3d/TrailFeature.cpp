#include "TrailFeature.h"

#include "FeatureRegistry.h"
#include "FlightTrailCurve.h"
#include "ViewportContext.h"
#include "ViewportKit.h"
#include "VoxelSceneFeature.h"
#include "VsgQtWidget.h"
#include "../../src/earth/VoxelTerrain.h"

#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vsgraysim/earth/VoxelOcean.h>
#include <vsg/all.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace vsgraysim::viewport3d {
namespace {
constexpr double life = 18.;
constexpr double maxSampleGap = 2.;
constexpr size_t maxTracks = 128, maxSamples = 1024, maxSegments = 16384;
constexpr size_t segmentValues = 7;

bool finite(const vsg::dvec3& value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

vsg::vec4 trailColor(int faction)
{
    if (faction==1) return {.33f,.65f,1.f,1.f};
    if (faction==2) return {1.f,.36f,.30f,1.f};
    return {.11f,.72f,.96f,1.f};
}

vsg::vec4 direction(const vsg::dvec3& tangent, const vsg::dvec3& fallback)
{
    const auto vector=vsg::length(tangent)>1e-8 ? tangent : fallback;
    return {vsg::vec3(vsg::normalize(vector)),0.f};
}

std::optional<vsg::dvec3> groundUnder(const earth::VoxelSceneSnapshot& scene, IGeoTerrainQuery* geo,
    const vsg::dmat4& sceneToWorld, const vsg::dvec3& point, double time)
{
    constexpr double reach=1000000.;
    constexpr vsg::dvec3 down(0.,-1.,0.);
    const auto hit=earth::raycastVoxelScene(scene,simcore::toBody(point+vsg::dvec3(0.,.25,0.)),simcore::toBody(down),reach,true);
    double height=hit?hit->position.y:-1e20;
    if (scene.ocean && scene.ocean->contains(point.x,point.z)) {
        height=std::max(height,scene.ocean->surface(point.x,point.z,time,false).height);
    } else if (!hit && geo && geo->hasAuthoritativeSurface()) {
        const auto world=sceneToWorld*point;
        const auto llh=simcore::geo::ecefToGeodetic(world.x,world.y,world.z);
        double elevation;
        if (geo->groundElevation(llh.x,llh.y,elevation))
            height=(vsg::inverse(sceneToWorld)*simcore::geo::geodeticToECEF(llh.x,llh.y,elevation)).y;
    }
    if (height<=-1e19 || point.y-height<.4) return {};
    return vsg::dvec3(point.x,height+.25,point.z);
}
}

TrailFeature::Binding TrailFeature::readBinding(const nlohmann::json& entry)
{
    const auto point=entry.at("mount_local_m").get<std::array<double,3>>();
    return {entry.at("enabled").get<bool>(),entry.at("configured").get<bool>(),{point[0],point[1],point[2]}};
}

void TrailFeature::configure(const nlohmann::json& params)
{
    smooth_=params.value("smooth_sampling",smooth_);
    if (const auto bindings=params.find("platform_bindings"); bindings!=params.end()) {
        platformBindings_.clear();
        for (const auto& [id,entry]:bindings->items()) platformBindings_.emplace(id,readBinding(entry));
        lastVoxelRevision_=uint64_t(-1);
    }
    dirty_=true;
}

void TrailFeature::onAttach(ViewportContext& ctx)
{
    ctx_=&ctx;
    const auto path=gui::ViewportKit::resolveAssetPath("shaders/viewport");
    vsg::ShaderStages stages{
        vsg::ShaderStage::read(VK_SHADER_STAGE_VERTEX_BIT,"main",path+"/observed_trail.vert"),
        vsg::ShaderStage::read(VK_SHADER_STAGE_FRAGMENT_BIT,"main",path+"/observed_trail.frag")};
    auto compiler=vsg::ShaderCompiler::create();
    if (!stages[0] || !stages[1] || !compiler || !compiler->supported() || !compiler->compile(stages)) {
        spdlog::warn("TrailFeature: could not compile the observation trail shaders");
        return;
    }
    auto shader=vsg::ShaderSet::create(stages);
    shader->addPushConstantRange("camera","",VK_SHADER_STAGE_VERTEX_BIT,0,128);
    shader->addDescriptorBinding("segments","",0,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,{});
    shader->addDescriptorBinding("parameters","",0,1,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,{});
    segments_=vsg::vec4Array::create(segmentValues*maxSegments,vsg::vec4{});
    parameters_=vsg::vec4Array::create(1,vsg::vec4{});
    segments_->properties.dataVariance=parameters_->properties.dataVariance=vsg::DYNAMIC_DATA;
    auto pipeline=vsg::GraphicsPipelineConfigurator::create(shader);
    pipeline->assignDescriptor("segments",segments_);
    pipeline->assignDescriptor("parameters",parameters_);
    for (const auto& state:pipeline->pipelineStates) {
        if (auto depth=state.cast<vsg::DepthStencilState>()) {
            depth->depthWriteEnable=VK_FALSE;
            depth->depthCompareOp=VK_COMPARE_OP_GREATER_OR_EQUAL;
        }
        if (auto raster=state.cast<vsg::RasterizationState>()) raster->cullMode=VK_CULL_MODE_NONE;
        if (auto blend=state.cast<vsg::ColorBlendState>()) for (auto& a:blend->attachments) {
            a.blendEnable=VK_TRUE;
            a.srcColorBlendFactor=VK_BLEND_FACTOR_ONE;
            a.dstColorBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            a.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE;
            a.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        }
    }
    shader->variants.emplace(pipeline->shaderHints,shader->stages);
    pipeline->init();
    auto group=vsg::StateGroup::create();
    pipeline->copyTo(group);
    draw_=vsg::Draw::create(12,0,0,0);
    group->addChild(draw_);
    auto layer=vsg::Layer::create();
    layer->binNumber=1;
    layer->child=group;
    root_=vsg::Group::create();
    root_->addChild(layer);
    if (enabled_) mount(true);
}

void TrailFeature::onDetach(ViewportContext&)
{
    mount(false);
    clear();
    root_={};
    draw_={};
    segments_={};
    parameters_={};
    ctx_=nullptr;
}

void TrailFeature::setEnabled(bool on)
{
    enabled_=on;
    mount(on);
}

void TrailFeature::mount(bool visible)
{
    if (!root_ || !ctx_) return;
    const auto wanted=visible ? ctx_->contentRoot() : vsg::ref_ptr<vsg::Group>{};
    if (wanted==attachedRoot_) return;
    if (attachedRoot_ && wanted) clear();
    if (attachedRoot_) {
        auto& children=attachedRoot_->children;
        children.erase(std::remove(children.begin(),children.end(),root_),children.end());
    }
    attachedRoot_=wanted;
    if (attachedRoot_) attachedRoot_->addChild(root_);
    ctx_->requestCompile();
}

void TrailFeature::addPoint(const std::string& id, const vsg::dvec3& pos, int faction,
                            double time, std::optional<vsg::dvec3> velocity, std::optional<vsg::dvec3> ground)
{
    if (id.empty() || !finite(pos) || !std::isfinite(time) || time<0.) return;
    if (velocity && !finite(*velocity)) velocity.reset();
    if (ground && !finite(*ground)) ground.reset();
    if (time<lastSampleTime_) clear();
    if (lastSampleTime_<0.) clockOrigin_=time;
    lastSampleTime_=time;
    if (tracks_.size()>=maxTracks && tracks_.find(id)==tracks_.end()) return;
    auto& track=tracks_[id];
    track.faction=faction;
    auto& history=track.samples;
    bool startsRun=history.empty();
    if (!history.empty()) {
        const auto& previous=history.back();
        const double dt=time-previous.time;
        const double distance=vsg::length(pos-previous.position);
        if (dt==0. && distance<.02) {
            if (previous.ground!=ground) {history.back().ground=ground;dirty_=true;}
            return;
        }
        if (dt==0.) {
            history.pop_back();
            startsRun=true;
        } else {
            startsRun=dt>maxSampleGap;
            if (velocity && previous.velocity) {
                const double speed=std::max(vsg::length(*velocity),vsg::length(*previous.velocity));
                startsRun=startsRun || distance>std::max(25.,speed*dt*2.5+10.);
            }
        }
    }
    history.push_back({pos,time,velocity,ground,startsRun});
    while (history.size()>maxSamples) history.pop_front();
    dirty_=true;
}

void TrailFeature::onFrame(ViewportContext& ctx, const FrameTick& tick)
{
    if (!draw_) return;
    mount(true);
    const auto sceneTime=sampleVoxelTracks(ctx);
    visibleTime_=sceneTime.value_or(tick.simulation_clock ? tick.elapsed_sec : std::max(tick.elapsed_sec,lastSampleTime_));
    for (auto it=tracks_.begin(); it!=tracks_.end();) {
        auto& history=it->second.samples;
        while (!history.empty() && history.front().time<visibleTime_-life-1.) {
            history.pop_front();
            dirty_=true;
        }
        if (history.empty()) it=tracks_.erase(it);
        else ++it;
    }
    if (dirty_) refreshSegments();
    const auto* widget=ctx.widget();
    const float pixelScale=float(widget->devicePixelRatioF());
    const vsg::vec4 values(std::max(1.f,float(widget->width())*pixelScale),
                           std::max(1.f,float(widget->height())*pixelScale),
                           float(visibleTime_-clockOrigin_),float(life));
    if ((*parameters_)[0]!=values) {
        (*parameters_)[0]=values;
        parameters_->dirty();
    }
}

std::optional<double> TrailFeature::sampleVoxelTracks(ViewportContext& ctx)
{
    const auto* feature=ctx.featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
    const auto snapshot=feature && feature->enabled() ? feature->snapshot() : nullptr;
    if (!snapshot) {
        if (lastVoxelTime_>=0.) clear();
        return {};
    }
    const double time=snapshot->timeSeconds();
    const auto contentModel=ctx.contentModel();
    const auto sceneToWorld=simcore::geo::makeEnuToWorldMatrix(snapshot->anchor);
    const auto chart=vsg::inverse(contentModel)*sceneToWorld;
    if (time<lastVoxelTime_ || (lastVoxelTime_>=0. && chart!=lastSceneChart_)) clear();
    const auto* geo=ctx.geoQuery();
    const auto terrainRevision=geo?geo->revision():0;
    if (time==lastVoxelTime_ && snapshot->revision==lastVoxelRevision_ &&
        lastTerrainRevision_==terrainRevision) return time;
    const bool reproject=lastVoxelTime_>=0. && (lastTerrainRevision_!=terrainRevision ||
        (time==lastVoxelTime_ && snapshot->revision!=lastVoxelRevision_));
    if (reproject) {
        const auto toScene=vsg::inverse(chart);
        for (auto& [id,track]:tracks_) for (auto& sample:track.samples) {
            const auto point=groundUnder(*snapshot,ctx.geoQuery(),sceneToWorld,toScene*sample.position,sample.time);
            sample.ground=point?std::optional(chart*(*point)):std::nullopt;
        }
        dirty_=true;
    }
    lastVoxelTime_=time;
    lastVoxelRevision_=snapshot->revision;
    lastTerrainRevision_=terrainRevision;
    lastSceneChart_=chart;
    auto bindings=platformBindings_;
    if (snapshot->scenePresentation.is_object() && snapshot->scenePresentation.value("tick",uint64_t(-1))==snapshot->tick)
        for (const auto& row:snapshot->scenePresentation.value("platforms",nlohmann::json::array()))
            if (row.contains("scene_object") && row.contains("flight_trail")) {
                try {
                    bindings.insert_or_assign(row.at("scene_object").get<std::string>(),readBinding(row.at("flight_trail")));
                } catch (const nlohmann::json::exception&) {}
            }
    std::set<std::string> seen;
    for (const auto& [id,object]:snapshot->objects) {
        if (object.role!="target" || !object.parentId.empty() || object.rotor || object.body.motion=="static" ||
            !object.volume || !object.volume->occupiedCount()) continue;
        const auto flag=object.provenance.find("visual_flight_trail");
        const auto file=object.provenance.find("path");
        const std::string path=file!=object.provenance.end() && file->is_string() ? file->get<std::string>() : std::string{};
        const auto binding=bindings.find(id);
        const bool authored=flag!=object.provenance.end() && flag->is_boolean();
        const bool legacy=path.find("F-16.")!=std::string::npos || path.find("MQ-9.")!=std::string::npos ||
            path.find("AH-64.")!=std::string::npos || path.find("SkywalkerX8/x8_body.")!=std::string::npos;
        const bool registered=binding!=bindings.end();
        const bool show=registered && (binding->second.configured || !authored) ? binding->second.enabled :
            authored ? flag->get<bool>() : legacy;
        if (!show) continue;
        const auto pose=simcore::toScene(object.pose(snapshot->tick,snapshot->fixedStep));
        const auto point=pose*(registered?binding->second.mount:vsg::dvec3{});
        const auto ground=groundUnder(*snapshot,ctx.geoQuery(),sceneToWorld,point,time);
        const auto velocity=simcore::toScene(object.velocity)+vsg::cross(simcore::toScene(object.angularVelocity),point-pose*vsg::dvec3{});
        const auto v=chart*vsg::dvec4(velocity,0.);
        addPoint(id,chart*point,0,time,vsg::dvec3(v.x,v.y,v.z),ground?std::optional(chart*(*ground)):std::nullopt);
        seen.insert(id);
    }
    for (const auto& id:voxelTrackIds_) if (!seen.count(id)) removeTrack(id);
    voxelTrackIds_=std::move(seen);
    return time;
}

void TrailFeature::removeTrack(const std::string& id)
{
    dirty_=tracks_.erase(id)>0 || dirty_;
}

void TrailFeature::clear()
{
    tracks_.clear();
    voxelTrackIds_.clear();
    lastSampleTime_=-1.;
    lastVoxelTime_=-1.;
    curtainSegments_=0;
    dirty_=true;
    if (draw_) draw_->instanceCount=0;
}

unsigned TrailFeature::segmentCount() const
{
    return draw_ ? draw_->instanceCount : 0;
}

std::optional<vsg::dvec3> TrailFeature::displayedTrackHead(const std::string& id) const
{
    const auto track=tracks_.find(id);
    if (!enabled_ || track==tracks_.end() || track->second.samples.empty()) return {};
    return track->second.samples.back().position;
}

void TrailFeature::refreshSegments()
{
    size_t count=0;
    curtainSegments_=0;
    for (const auto& [id, track]:tracks_) {
        const auto& history=track.samples;
        const auto color=trailColor(track.faction);
        for (size_t i=1; i<history.size() && count<maxSegments; ++i) {
            const auto& a=history[i-1];
            const auto& b=history[i];
            const auto chord=b.position-a.position;
            if (b.startsRun || vsg::length(chord)<.02) continue;
            const double dt=b.time-a.time;
            const FlightTrailCurve curve(a.position,b.position,a.velocity,b.velocity,dt);
            const bool smooth=smooth_ && (a.velocity || b.velocity);
            const int steps=smooth ? std::clamp(int(std::ceil(dt*16.)),1,10) : 1;
            const auto tangent=[&](const Sample& sample, double t) {
                if (smooth && sample.velocity) {
                    const auto d=curve.tangent(t);
                    if (vsg::length(d)>1e-8) return direction(d,chord);
                }
                return direction(chord,chord);
            };
            auto left=vsg::vec4(vsg::vec3(a.position),float(a.time-clockOrigin_));
            auto leftDirection=tangent(a,0.);
            const bool curtain=a.ground && b.ground;
            const auto groundDelta=curtain?(*b.ground-*a.ground)-(b.position-a.position):vsg::dvec3{};
            const auto leftOffset=curtain?*a.ground-a.position:vsg::dvec3{};
            auto previousGround=curtain?*a.ground:a.position;
            for (int step=1; step<=steps && count<maxSegments; ++step) {
                const double t=double(step)/steps;
                const auto point=smooth ? curve.at(t) : b.position;
                const auto right=vsg::vec4(vsg::vec3(point),float(a.time+dt*t-clockOrigin_));
                const auto rightDirection=step==steps ? tangent(b,1.) : direction(curve.tangent(t),chord);
                const auto currentGround=curtain?point+leftOffset+groundDelta*t:point;
                const size_t at=count++*segmentValues;
                (*segments_)[at]=left;
                (*segments_)[at+1]=right;
                (*segments_)[at+2]=leftDirection;
                (*segments_)[at+3]=rightDirection;
                (*segments_)[at+4]=color;
                (*segments_)[at+5]=vsg::vec4(vsg::vec3(previousGround),curtain?1.f:0.f);
                (*segments_)[at+6]=vsg::vec4(vsg::vec3(currentGround),0.f);
                if (curtain) ++curtainSegments_;
                left=right;
                leftDirection=rightDirection;
                previousGround=currentGround;
            }
        }
    }
    draw_->instanceCount=uint32_t(count);
    if (count) segments_->dirty();
    dirty_=false;
}

VSGVP_REGISTER_FEATURE(TrailFeature);

} // namespace vsgraysim::viewport3d
