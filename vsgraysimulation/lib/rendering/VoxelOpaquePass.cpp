#include "VoxelOpaquePass.h"
#include "VsgGraphicsPipelineBinding.h"

#include <vsgraysim/earth/LocalLightingSurfaceBinding.h>
#include <vsgraysim/earth/TransparentSurfaceBinding.h>
#include <vsgraysim/scene_graph/VoxelSceneGraph.h>
#include <vsg/all.h>
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <optional>
#include <string_view>

namespace vsgraysim::render {
namespace {

DrawMatrix drawMatrix(const vsg::dmat4& source) {
    DrawMatrix result{};
    const vsg::mat4 converted(source);
    std::copy_n(converted.data(),result.size(),result.data());
    return result;
}

}

bool voxelOpaqueDrawsEnabled() {
    const auto* value=std::getenv("VSGRAYSIM_VOXEL_OPAQUE_DRAWS");
    return !value||std::string_view(value)=="1";
}

void OpaqueLegacyBranch::accept(vsg::RecordTraversal& traversal) const {
    const auto view=traversal.getCommandBuffer()->viewID;
    if((explicit_&&view==mainView_)||(explicitShadow_&&view==shadowView_))return;
    vsg::Group::accept(traversal);
}

namespace {

struct Material {
    vsg::ref_ptr<vsg::BindGraphicsPipeline> pipeline;
    std::array<vsg::ref_ptr<vsg::BindDescriptorSet>,4> sets;
    uint32_t viewSets=0;
    bool operator==(const Material&) const = default;
};

VoxelPageBound pageBound(const vsg::dsphere& sphere) {
    return {{sphere.center.x,sphere.center.y,sphere.center.z},sphere.radius};
}

struct ResourceEntry {
    Material material;
    vsg::ref_ptr<const vsg::Node> geometry;
    std::vector<VoxelPageBound> bounds;
    std::optional<VoxelPageBound> blend;
    bool operator==(const ResourceEntry&) const = default;
};

// Only the compatibility importer reads VSG topology. Material and geometry
// providers are pinned by the published resource table and by in-flight frames.
struct PublishedResources final : scene_graph::DrawResources {
    vsg::Group::Children roots;
    std::vector<ResourceEntry> entries;
    bool supported=false;

    bool import(const vsg::Node& node,ResourceEntry entry) {
        if(dynamic_cast<const OpaqueIndexedSource*>(&node)||typeid(node)==typeid(vsg::VertexIndexDraw)) {
            entry.geometry=&node;
            entries.push_back(std::move(entry));
            return true;
        }
        if(typeid(node)==typeid(vsg::StateGroup)) {
            const auto& group=static_cast<const vsg::StateGroup&>(node);
            for(const auto& command:group.stateCommands) {
                if(const auto bind=command.cast<vsg::BindGraphicsPipeline>()) {
                    entry.material.pipeline=bind;
                } else if(const auto bind=command.cast<vsg::BindDescriptorSet>()) {
                    if(bind->firstSet>=entry.material.sets.size()||!bind->dynamicOffsets.empty()||
                       bind->pipelineBindPoint!=VK_PIPELINE_BIND_POINT_GRAPHICS)return false;
                    entry.material.sets[bind->firstSet]=bind;
                    entry.material.viewSets&=~(1u<<bind->firstSet);
                } else if(const auto bind=command.cast<vsg::BindViewDescriptorSets>()) {
                    if(bind->firstSet>=entry.material.sets.size()||bind->pipelineBindPoint!=VK_PIPELINE_BIND_POINT_GRAPHICS)
                        return false;
                    entry.material.viewSets|=1u<<bind->firstSet;
                } else return false;
            }
            return importChildren(group,entry);
        }
        if(typeid(node)==typeid(vsg::Group))return importChildren(static_cast<const vsg::Group&>(node),entry);
        if(typeid(node)==typeid(vsg::CullNode)) {
            const auto& cull=static_cast<const vsg::CullNode&>(node);
            entry.bounds.push_back(pageBound(cull.bound));
            return !cull.child||import(*cull.child,std::move(entry));
        }
        if(typeid(node)==typeid(vsg::DepthSorted)) {
            const auto& glass=static_cast<const vsg::DepthSorted&>(node);
            if(glass.binNumber!=10||entry.blend)return false;
            entry.blend=pageBound(glass.bound);
            entry.bounds.push_back(*entry.blend);
            return !glass.child||import(*glass.child,std::move(entry));
        }
        if(typeid(node)==typeid(vsg::Switch)) {
            for(const auto& child:static_cast<const vsg::Switch&>(node).children) {
                if(child.mask==vsg::MASK_OFF)continue;
                if(child.mask!=vsg::MASK_ALL||(child.node&&!import(*child.node,entry)))return false;
            }
            return true;
        }
        return false;
    }

    bool importChildren(const vsg::Group& group,const ResourceEntry& entry) {
        for(const auto& child:group.children)if(child&&!import(*child,entry))return false;
        return true;
    }
};

bool materialCommand(VoxelOpaqueCommand& draw,const ResourceEntry& entry,const vsg::View& view,uint32_t deviceId) {
    const auto& material=entry.material;
    const auto* pipeline=material.pipeline?material.pipeline->pipeline.get():nullptr;
    if(!pipeline||!pipeline->layout)return false;
    const auto& layout=*pipeline->layout;
    if(layout.setLayouts.size()>draw.sets.size()||layout.pushConstantRanges.size()!=1)return false;
    const auto& push=layout.pushConstantRanges.front();
    if(push.offset!=0||push.size!=2*sizeof(DrawMatrix))return false;
    bool blend=false;
    for(const auto& state:pipeline->pipelineStates)
        if(const auto* color=state->cast<vsg::ColorBlendState>())
            for(const auto& attachment:color->attachments)blend|=attachment.blendEnable!=0;
    if(blend!=entry.blend.has_value())return false;
    const auto* native=material.pipeline->cast<VsgGraphicsPipelineBinding>();
    draw.pipeline=native?native->compiledPipeline(deviceId,view.viewID):pipeline->validated_vk(view.viewID);
    if(!draw.pipeline)return false;
    draw.layout=layout.vk(deviceId);
    draw.pushStages=push.stageFlags;
    draw.setCount=uint32_t(layout.setLayouts.size());
    for(uint32_t i=0;i<draw.setCount;++i) {
        // Opaque and transparent variants share set indices. An empty
        // layout is a reserved index and requires no descriptor binding.
        const bool viewSet=(material.viewSets&(1u<<i))!=0;
        if(!viewSet&&!material.sets[i]&&layout.setLayouts[i]->bindings.empty())continue;
        const vsg::DescriptorSet* set=nullptr;
        if(viewSet) {
            if(view.viewDependentState)set=view.viewDependentState->descriptorSet.get();
        } else if(material.sets[i]) {
            set=earth::opaqueTransmissionDescriptor(*material.sets[i],&view);
            if(!set)set=earth::surfaceFrameDescriptor(*material.sets[i]);
        }
        if(!set||!(draw.sets[i]=set->vk(deviceId)))return false;
    }
    return draw.layout!=VK_NULL_HANDLE;
}

bool visibleGeometry(const ResourceEntry& entry,const vsg::dmat4& clip,uint32_t deviceId,
                     std::vector<OpaqueIndexedDraw>& geometry,bool shadow) {
    if(const auto* source=dynamic_cast<const OpaqueIndexedSource*>(entry.geometry.get()))
        return shadow?source->shadowGeometry(deviceId,clip,geometry):source->opaqueGeometry(deviceId,clip,geometry);
    const auto& mesh=static_cast<const vsg::VertexIndexDraw&>(*entry.geometry);
    if(!mesh.indexCount||!mesh.instanceCount)return true;
    OpaqueIndexedDraw draw;
    if(!compiledIndexedDraw(draw,mesh,deviceId))return false;
    geometry.push_back(draw);
    return true;
}

class ViewBatches {
public:
    ViewBatches(const VoxelOpaqueScene& scene,const vsg::View& view,uint32_t deviceId)
        :view_(view),deviceId_(deviceId),projection_(view.camera->projectionMatrix->transform()),
         chartToView_(view.camera->viewMatrix->transform()*scene.worldFromChart) {}

    bool append(const VoxelOpaqueObject& object,VoxelDrawBatch& batches,bool shadow) {
        const auto* resources=dynamic_cast<const PublishedResources*>(object.resources.get());
        if(!resources||!resources->supported)return false;
        const auto localToView=chartToView_*object.chartFromLocal;
        const auto localToClip=projection_*localToView;
        std::array<double,16> clip{};
        std::copy_n(localToClip.data(),clip.size(),clip.data());
        const auto modelView=drawMatrix(localToView);
        for(const auto& entry:resources->entries) {
            if(shadow&&entry.blend)return false;
            if(std::any_of(entry.bounds.begin(),entry.bounds.end(),[&](const auto& b){return !visibleVoxelPage(clip,b);}))continue;
            geometry_.clear();
            if(!visibleGeometry(entry,localToClip,deviceId_,geometry_,shadow))return false;
            if(geometry_.empty())continue;
            VoxelOpaqueCommand command;
            if(!materialCommand(command,entry,view_,deviceId_))return false;
            command.modelView=modelView;
            auto& batch=entry.blend?batches.transparent:batches.opaque;
            if(entry.blend) {
                const auto& c=entry.blend->center;
                command.depth=-(localToView*vsg::dvec3(c[0],c[1],c[2])).z;
                if(!std::isfinite(command.depth))command.depth=0.;
            }
            for(const auto& draw:geometry_) {
                command.geometry=draw;
                batch.push_back(command);
            }
        }
        return true;
    }

    DrawMatrix projection() const { return drawMatrix(projection_); }
private:
    const vsg::View& view_;
    uint32_t deviceId_;
    vsg::dmat4 projection_,chartToView_;
    std::vector<OpaqueIndexedDraw> geometry_;
};

}

std::shared_ptr<const scene_graph::DrawResources> prepareVoxelDrawResources(
    const vsg::Group& placement,std::shared_ptr<const scene_graph::DrawResources> reuse) {
    const auto* previous=dynamic_cast<const PublishedResources*>(reuse.get());
    if(previous&&previous->roots==placement.children)return reuse;
    auto resources=std::make_shared<PublishedResources>();
    resources->roots=placement.children;
    resources->supported=resources->importChildren(placement,{});
    if(!resources->supported)resources->entries.clear();
    if(previous&&resources->supported&&previous->supported&&previous->entries==resources->entries)return reuse;
    return resources;
}

VoxelOpaqueStats VoxelOpaquePass::prepare(const VoxelOpaqueScene& scene,const vsg::View& view,uint32_t deviceId) {
    batches_.opaque.clear();
    batches_.transparent.clear();
    recordedDraws_=0;
    viewId_=view.viewID;
    shadowDraws_=0;
    ViewBatches viewBatches(scene,view,deviceId);
    projection_=viewBatches.projection();
    VoxelOpaqueStats stats{scene.revision,scene.contentRevision,scene.tick};
    for(const auto& object:scene.objects) {
        auto& branch=*object.branch;
        const auto opaqueBegin=batches_.opaque.size(),blendBegin=batches_.transparent.size();
        const bool supported=viewBatches.append(object,batches_,false);
        branch.submittedElsewhere(viewId_,supported);
        if(!supported) {
            batches_.opaque.resize(opaqueBegin);
            batches_.transparent.resize(blendBegin);
            ++stats.fallbackObjects;
            continue;
        }
        if(batches_.opaque.size()==opaqueBegin&&batches_.transparent.size()==blendBegin)continue;
        if(object.terrain)++stats.terrainObjects;
        else ++stats.targetObjects;
    }
    sortVoxelBatches(batches_);
    stats.draws=uint32_t(batches_.opaque.size()+batches_.transparent.size());
    stats.transparentDraws=uint32_t(batches_.transparent.size());
    const auto countIndirect=[](const auto& batch) {
        return std::count_if(batch.begin(),batch.end(),[](const auto& draw){return draw.geometry.indirect!=VK_NULL_HANDLE;});
    };
    stats.indirectDraws=uint32_t(countIndirect(batches_.opaque)+countIndirect(batches_.transparent));
    return stats;
}

void VoxelOpaquePass::accept(vsg::RecordTraversal& traversal) const { record(traversal,batches_.opaque); }
void VoxelOpaquePass::recordTransparent(vsg::RecordTraversal& traversal) const { record(traversal,batches_.transparent); }

void VoxelOpaquePass::recordShadow(vsg::RecordTraversal& traversal,const VoxelOpaqueScene& scene) const {
    auto& command=*traversal.getCommandBuffer();
    if(command.viewID==viewId_||!command.viewDependentState||scene.objects.empty())return;
    const auto* view=command.viewDependentState->view;
    if(!view||view->viewID!=command.viewID||view->mask!=vsg::Mask(1)||!view->camera)return;
    ViewBatches viewBatches(scene,*view,command.deviceID);
    VoxelDrawBatch shadow;
    for(const auto& object:scene.objects) {
        const auto first=shadow.opaque.size();
        const bool supported=viewBatches.append(object,shadow,true);
        object.branch->shadowCastElsewhere(view->viewID,supported);
        if(!supported)shadow.opaque.resize(first);
    }
    if(shadow.opaque.empty())return;
    if(view->camera->viewportState)view->camera->viewportState->record(command);
    shadowDraws_+=recordVoxelOpaqueCommands(command,viewBatches.projection(),shadow.opaque);
    auto& state=*traversal.getState();
    state.dirtyStateStacks();
    state.projectionMatrixStack.dirty=true;
    state.modelviewMatrixStack.dirty=true;
}

void VoxelOpaquePass::record(vsg::RecordTraversal& traversal,std::span<const VoxelOpaqueCommand> draws) const {
    auto& command=*traversal.getCommandBuffer();
    if(draws.empty()||command.viewID!=viewId_)return;
    recordedDraws_+=recordVoxelOpaqueCommands(command,projection_,draws);
    auto& state=*traversal.getState();
    state.dirtyStateStacks();
    state.projectionMatrixStack.dirty=true;
    state.modelviewMatrixStack.dirty=true;
}

}
