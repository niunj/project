#include <vsgraysim/render/VoxelSceneResources.h>
#include "TerrainDisplayPages.h"
#include "MaterialTextureBinding.h"
#include "MaterialMipImages.h"
#include <vsgraysim/render/VulkanGeometryPagePool.h>
#include <vsgraysim/render/VulkanTexturePagePool.h>
#include <filesystem>
#include <vsgraysim/earth/SurfaceClusters.h>
#include <vsgraysim/earth/TerrainDisplay.h>
#include <vsgraysim/earth/TerrainCloudShadow.h>
#include <vsgraysim/earth/VoxelEarthPatch.h>
#include <vsgraysim/earth/VoxelOcean.h>
#include <vsgraysim/earth/VoxelOceanDisplay.h>
#include <vsgraysim/render/SceneGpuPages.h>
#include <vsgraysim/render/StreamedScenePages.h>
#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vsg/all.h>
#include <spdlog/spdlog.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace vsgraysim::render {
namespace {
vsg::dbox sceneBounds(const earth::VoxelBounds& b) {return {simcore::toScene(b.min),simcore::toScene(b.max)};}
vsg::ref_ptr<vsg::Node> compilationRoot(vsg::ref_ptr<vsg::Node> draw,const earth::VoxelSceneDisplay& display) {
    if(!display.clusters)return draw;
    auto group=vsg::Group::create();
    group->addChild(display.clusters->commands());group->addChild(draw);
    return group;
}
struct TerrainLightingBindings : vsg::Inherit<vsg::Object,TerrainLightingBindings> {
    std::vector<std::shared_ptr<earth::TerrainCloudShadow>> passes;
    struct Entry {
        const void* source = nullptr;
        const void* clouds = nullptr;
        std::shared_ptr<earth::TerrainCloudShadow> pass;
        std::shared_ptr<TerrainDisplayPages> pages;
        std::shared_ptr<TerrainGeometryPages> geometryPages;
        earth::EarthSurfaceSnapshotPtr surface;
        bool atlasReused=false,managed=false;
    };
    std::map<std::string,Entry> cached;
};
struct OceanLightingBindings : vsg::Inherit<vsg::Object,OceanLightingBindings> {std::shared_ptr<earth::VoxelOceanDisplay> pass;};

struct DeviceTargetBindings : vsg::Inherit<vsg::Object,DeviceTargetBindings> {
    std::map<std::string,std::shared_ptr<render::TargetGeometryPages>> targets;
};

struct TargetMaterialBindings : vsg::Inherit<vsg::Object,TargetMaterialBindings> {
    struct Detail {
        VulkanTexturePagePool::Ticket page;
        vsg::ref_ptr<vsg::Sampler> sampler;
        uint64_t key=0;
    };
    struct Entry {
        vsg::ref_ptr<vsg::Node> source,fallback,active;
        earth::SurfaceMaterialImages images;
        std::array<Detail,size_t(earth::MaterialTexture::Count)> detail;
        vsg::dbox bounds;
        bool hasDetail() const {
            return std::any_of(detail.begin(),detail.end(),[](const auto& channel){return bool(channel.page);});
        }
    };
    std::map<std::string,Entry> entries;
    bool lod=false;
};

bool useSceneGraph() {
    const auto* setting=std::getenv("VSGRAYSIM_VOXEL_SCENE_GRAPH");
    return !setting||std::string_view(setting)=="1"||render::voxelOpaqueDrawsEnabled()||render::useSceneGpuPages();
}

bool auditGpuPages() {
    return render::useSceneGpuPages()||std::getenv("VSGRAYSIM_SCENE_GRAPH_CAPTURE");
}

std::string geometrySceneId(const nlohmann::json& options,const earth::VoxelSceneSnapshot& scene) {
    if(const auto name=options.value("geometry_scene",std::string{});!name.empty())return name;
    if(const auto path=options.value("scene_json",std::string{});!path.empty()) {
        std::error_code error;
        const auto canonical=std::filesystem::weakly_canonical(path,error);
        return error?path:canonical.string();
    }
    const auto& anchor=scene.anchor;
    return nlohmann::json::array({anchor.lat_deg,anchor.lon_deg,anchor.alt_m,anchor.heading_deg}).dump();
}

struct TargetPagePreparation {
    const std::string& scene;
    const std::string& object;
    std::vector<GeometryPageInput>& inputs;
    uint32_t page=0;

    vsg::ref_ptr<vsg::Node> wrap(const vsg::ref_ptr<vsg::Node>& node) {
        if(typeid(*node)==typeid(vsg::VertexIndexDraw)) {
            auto& draw=static_cast<vsg::VertexIndexDraw&>(*node);
            const GeometryPageAddress address{scene,object,GeometryPageKind::Target,page++};
            if(VulkanGeometryPagePool::belongsTo(draw,address))return node;
            if(!draw.indices||!draw.indices->data)return node;
            auto next=vsg::VertexIndexDraw::create(draw);
            next->assignIndices(draw.indices->data);
            inputs.push_back({address,next});
            return next;
        }
        if(typeid(*node)==typeid(vsg::DepthSorted)) {
            auto& sorted=static_cast<vsg::DepthSorted&>(*node);
            auto child=sorted.child?wrap(sorted.child):sorted.child;
            if(child==sorted.child)return node;
            auto next=vsg::DepthSorted::create(sorted);
            next->child=std::move(child);
            return next;
        }
        const auto state=node.cast<vsg::StateGroup>();
        const auto group=node.cast<vsg::Group>();
        if(!group||(!state&&typeid(*group)!=typeid(vsg::Group)))return node;
        auto children=group->children;
        for(auto& child:children)if(child)child=wrap(child);
        if(children==group->children)return node;
        auto next=state?vsg::ref_ptr<vsg::Group>(vsg::StateGroup::create(*state)):vsg::Group::create(*group);
        next->children=std::move(children);
        return next;
    }
};

GeometryPageUpload publishGeometry(VulkanGeometryPagePool& pool,earth::VoxelSceneDisplay& display,
        const earth::VoxelSceneSnapshot& snapshot,const std::string& scene) {
    std::vector<GeometryPageInput> inputs;
    if(const auto* lighting=display.node->getObject<TerrainLightingBindings>("voxel-earth-lighting"))
        for(const auto& [id,entry]:lighting->cached)if(entry.geometryPages) {
            const auto& pages=entry.geometryPages->draws;
            for(size_t i=0;i<pages.size();++i)if(pages[i]) {
                GeometryPageAddress address{scene,id,GeometryPageKind::Terrain,uint32_t(i)};
                if(!VulkanGeometryPagePool::belongsTo(*pages[i],address))
                    inputs.push_back({std::move(address),pages[i]});
            }
        }
    // The existing budgeted target LOD path manages its own base and fine ranges.
    const auto* streamed=display.node->getObject<DeviceTargetBindings>("device-target-pages");
    if(!snapshot.ocean)
        for(auto& [id,drawing]:display.drawings) {
            const auto& object=snapshot.objects.at(id);
            if(drawing.terrain||(streamed&&streamed->targets.contains(id))||
               (object.role!="target"&&!object.body.fracture&&object.parentId.empty()))continue;
            auto& children=display.placements.at(id)->children;
            if(children.size()!=1||children.front()!=drawing.node)continue;
            TargetPagePreparation preparation{scene,id,inputs};
            drawing.node=children.front()=preparation.wrap(drawing.node);
        }
    return pool.upload(inputs);
}

scene_graph::SceneState renderState(const earth::VoxelSceneSnapshot& source) {
    scene_graph::SceneState state;
    state.tick=source.tick;
    state.revision=source.revision;
    state.contentRevision=source.contentRevision;
    state.anchor={source.anchor.lat_deg,source.anchor.lon_deg,source.anchor.alt_m,source.anchor.heading_deg};
    for(const auto& [id,object]:source.objects) {
        auto& entry=state.objects[id];
        entry.geometry=object.geometry;
        entry.occupancy=object.volume;
        entry.tint=object.material.at("color_rgba").get<std::array<float,4>>();
        entry.moves=object.body.motion!="static"||bool(object.rotor);
        const auto pose=object.pose(source.tick,source.fixedStep);
        for(int c=0;c<4;++c)for(int r=0;r<4;++r)entry.pose[4*c+r]=pose[c][r];
        if(object.earth&&object.parentId.empty()&&object.body.motion=="static") {
            const auto bounds=object.earth->bounds();
            const auto cell=object.earth->cellSize();
            entry.terrain=scene_graph::TerrainGrid{bounds.min.x,bounds.min.z,cell,
                int(std::lround((bounds.max.x-bounds.min.x)/cell)),
                int(std::lround((bounds.max.z-bounds.min.z)/cell))};
        }
    }
    return state;
}

vsg::ref_ptr<vsg::Group> changedDraws(earth::VoxelSceneDisplay& next,const earth::VoxelSceneDisplay* previous) {
    auto delta=vsg::Group::create();
    const auto* currentLights=next.node->getObject<TerrainLightingBindings>("voxel-earth-lighting");
    const auto* oldLights=previous&&previous->node?
        previous->node->getObject<TerrainLightingBindings>("voxel-earth-lighting"):nullptr;
    if (next.clusters)
        if (auto commands=next.clusters->newBatchCommands()) delta->addChild(commands);
    for (const auto& [id,placement]:next.placements) {
        const auto old=previous?previous->placements.find(id):next.placements.end();
        if (placement->children.empty() ||
            (previous&&old!=previous->placements.end()&&old->second->children==placement->children)) continue;
        if(currentLights&&oldLights) {
            const auto current=currentLights->cached.find(id),prior=oldLights->cached.find(id);
            if(current!=currentLights->cached.end()&&prior!=oldLights->cached.end()&&current->second.geometryPages&&
               prior->second.geometryPages&&current->second.pass->node->stateCommands==prior->second.pass->node->stateCommands) {
                const auto& now=current->second.geometryPages->draws;
                const auto& oldPages=prior->second.geometryPages->draws;
                const auto first=delta->children.size();
                std::set<const vsg::Node*> staged;
                for(size_t i=0;i<now.size();++i) {
                    if(!now[i])continue;
                    const auto currentDraw=next.clusters?next.clusters->terrainPageDraw(id,i):nullptr;
                    const auto previousDraw=previous->clusters?previous->clusters->terrainPageDraw(id,i):nullptr;
                    if(i>=oldPages.size()||now[i]!=oldPages[i]||currentDraw!=previousDraw) {
                        auto child=currentDraw?currentDraw:vsg::ref_ptr<vsg::Node>(now[i]);
                        if(staged.insert(child.get()).second)delta->addChild(child);
                    }
                }
                if(delta->children.size()!=first)next.compiledObjects.push_back(id);
                continue;
            }
        }
        delta->addChild(placement);
        next.compiledObjects.push_back(id);
    }
    std::set<const vsg::Node*> oldContext;
    if (previous&&previous->node)
        for (size_t i=previous->placements.size();i<previous->node->children.size();++i)
            oldContext.insert(previous->node->children[i].get());
    for (size_t i=next.placements.size();i<next.node->children.size();++i) {
        const auto& child=next.node->children[i];
        if (!oldContext.contains(child.get())) delta->addChild(child);
    }
    return delta;
}
SceneCompiler::ContextSelectionFunction sceneCompileContexts(vsg::View* view) {
    std::vector<vsg::ref_ptr<vsg::View>> views;
    if(view) {
        views.emplace_back(view);
        if(view->viewDependentState)
            for(const auto& shadow:view->viewDependentState->shadowMaps)views.emplace_back(shadow.view);
    }
    return [views=std::move(views)](vsg::Context& context) {
        const auto current=context.view.ref_ptr();
        return current&&std::find(views.begin(),views.end(),current)!=views.end();
    };
}
}

bool VoxelSceneResources::streamDevicePages(const nlohmann::json& config) {
    const auto* enabled=std::getenv("VSGRAYSIM_DEVICE_PAGE_STREAMING");
    return config.value("device_page_streaming",enabled?std::string_view(enabled)=="1":
        config.value("terrain_display_paging",true));
}

VoxelSceneResources::VoxelSceneResources(VulkanSceneRenderer& renderer):renderer_(renderer) {}

void VoxelSceneResources::attach() {
    chart_=vsg::MatrixTransform::create();
    oceanCommands_=vsg::Switch::create();
    clusterCommands_=vsg::Switch::create();
    renderer_.environmentCompute()->addChild(oceanCommands_);
    renderer_.preRender()->addChild(clusterCommands_);
}

void VoxelSceneResources::detach() {
    if(!chart_)return;
    if(pageBudget_)pageBudget_->select(false,0,{});
    renderer_.setVoxelOpaqueScene({});
    renderer_.clearMotionInstances();
    if(display_.node)renderer_.retireSceneResource(compilationRoot(display_.node,display_));
    auto& commands=renderer_.preRender()->children;
    std::erase(renderer_.environmentCompute()->children,oceanCommands_);
    std::erase(commands,clusterCommands_);
    chart_=nullptr;
    oceanCommands_=nullptr;
    clusterCommands_=nullptr;
    display_={};
    pending_.reset();
    preparedSource_.reset();
    indexedSnapshot_.reset();
    presentedSnapshot_.reset();
    sceneGraph_.resetPublication();
    opaqueBranches_.clear();
    hiddenSwitches_.clear();
    hiddenObjects_.clear();
    contextKey_.clear();
    geometryScene_.clear();
    pendingGeometryScene_.clear();
    contextNode_=nullptr;
    contextOcean_.reset();
    pageBudget_.reset();
    sceneGraphStats_=pendingGpuPageStats_=gpuPageStats_=nullptr;
    displayPublications_=devicePageRevision_=0;
    pageUpdateMs_=pagePeakMs_=0.;
    paging_=pendingPaging_=posesNeedSync_=pageViewportHidden_=false;
}

void VoxelSceneResources::setEnabled(bool enabled) {
    enabled_=enabled;
    if(oceanCommands_)oceanCommands_->setAllChildren(enabled);
    if(clusterCommands_)clusterCommands_->setAllChildren(enabled);
}

bool VoxelSceneResources::needsPreparation(const earth::VoxelSceneSnapshot& next) const {
    if(!presentedSnapshot_||!display_.node||next.contentRevision!=display_.contentRevision)return true;
    if(useSceneGraph())return sceneGraph_.compare(renderState(next)).rebuildDraws;
    const auto& previous=presentedSnapshot_->objects;
    if(next.objects.size()!=previous.size())return true;
    for(const auto& [id,object]:next.objects) {
        const auto old=previous.find(id);
        if(old==previous.end()||old->second.volume!=object.volume||old->second.geometry!=object.geometry)return true;
    }
    return false;
}

bool VoxelSceneResources::needsTerrainBindings(const nlohmann::json& options) const {
    return display_.node&&(render::useSceneGpuPages()||paging_||streamDevicePages(options))&&
        !display_.node->getObject<TerrainLightingBindings>("voxel-earth-lighting");
}

void VoxelSceneResources::prepare(earth::VoxelSceneSnapshotPtr snapshot,const VoxelSceneEnvironment& environment,
                                  const nlohmann::json& options,bool force,bool opening) try {
    if(!force&&snapshot->contentRevision==display_.contentRevision)return;
    const bool managed=streamDevicePages(options);
    const bool pageTerrain=managed||options.value("terrain_display_paging",false);
    const bool freshDraw=pageTerrain&&(!paging_||!display_.node||
        !display_.node->getObject<TerrainLightingBindings>("voxel-earth-lighting"));
    const auto scene=geometrySceneId(options,*snapshot);
    const bool rebuild=opening||std::getenv("VSGRAYSIM_SCENE_REBUILD_ALL")||
        (!geometryScene_.empty()&&scene!=geometryScene_);
    if(render::useSceneGpuPages()&&useNativeGeometryPages()&&!geometryPool_) {
        const auto& tasks=renderer_.viewer()->recordAndSubmitTasks;
        if(!tasks.empty())geometryPool_=VulkanGeometryPagePool::get(*tasks.front()->device,*tasks.front()->queue);
    }
    if(render::useSceneGpuPages()&&useNativeTexturePages()&&!texturePool_)
        texturePool_=VulkanTexturePagePool::get(*renderer_.sceneContext()->getOrCreateDevice());
    const auto textureBefore=texturePool_?texturePool_->usage():TexturePageUsage{};
    auto candidate=earth::makeVoxelSceneDisplay(*snapshot,(freshDraw||rebuild)?nullptr:&display_,true,
        std::getenv("VSGRAYSIM_REFERENCE_SKY_LIGHTING")?nullptr:environment.clouds,bool(texturePool_)&&managed);
    decorateContext(candidate,snapshot,environment,pageTerrain,managed,
                    environment.showContext&&!options.value("reference_local_geometry",false),scene);
    mountDevicePages(candidate,*snapshot,options,scene);
    const auto native=geometryPool_?publishGeometry(*geometryPool_,candidate,*snapshot,scene):GeometryPageUpload{};
    prepareClusters(candidate,options);
    if(texturePool_)prepareMaterialTextures(candidate,*snapshot,scene,managed);
    const auto textureAfter=texturePool_?texturePool_->usage():TexturePageUsage{};
    pendingGpuPageStats_=nullptr;
    if(renderer_.viewer()&&renderer_.viewer()->compileManager) {
        const auto* previous=rebuild?nullptr:&display_;
        auto delta=changedDraws(candidate,previous);
        const auto begin=std::chrono::steady_clock::now();
        auto device=renderer_.sceneContext()->getOrCreateDevice();
        render::SceneGpuUsage uploads;
        if(auditGpuPages())uploads=render::sceneGpuUsage(*delta,*device);
        double drawWaitMs=0.,compileMs=0.;
        if(opening||(display_.node&&!render::useSceneGpuPages())) {
            const auto wait=std::chrono::steady_clock::now();
            render::waitForSceneDraws(*renderer_.viewer());
            drawWaitMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-wait).count();
        }
        if(opening||!delta->children.empty()) {
            const auto compileStart=std::chrono::steady_clock::now();
            auto compileRoot=vsg::ref_ptr<vsg::Node>(delta);
            if(opening) {
                auto chart=vsg::MatrixTransform::create(simcore::geo::makeEnuToWorldMatrix(snapshot->anchor));
                chart->addChild(candidate.node);
                compileRoot=compilationRoot(chart,candidate);
            }
            auto compiled=renderer_.viewer()->compileManager->compile(compileRoot,sceneCompileContexts(renderer_.view()));
            if(!compiled)throw std::runtime_error("voxel scene update compile failed: "+compiled.message);
            renderer_.viewer()->publish(compiled);
            compileMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-compileStart).count();
            candidate.incrementalCompileMs=
                std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
        }
        if(auditGpuPages()) {
            const auto resident=render::sceneGpuUsage(*compilationRoot(candidate.node,candidate),*device);
            const auto terrain=candidate.clusters?candidate.clusters->terrainBatchStats():earth::SurfaceClusterDisplay::TerrainBatchStats{};
            pendingGpuPageStats_={{"content_revision",snapshot->contentRevision},
                {"geometry_upload_bytes",uploads.geometryUpload+native.bytes},
                {"texture_upload_bytes",uploads.textureUpload+textureAfter.uploadedBytes-textureBefore.uploadedBytes},
                {"texture_page_upload_bytes",textureAfter.uploadedBytes-textureBefore.uploadedBytes},
                {"texture_page_channels",{{"base_color",textureAfter.channelUploads[0]-textureBefore.channelUploads[0]},
                    {"normal",textureAfter.channelUploads[1]-textureBefore.channelUploads[1]},
                    {"roughness_metallic",textureAfter.channelUploads[2]-textureBefore.channelUploads[2]},
                    {"emission",textureAfter.channelUploads[3]-textureBefore.channelUploads[3]}}},
                {"native_geometry_upload",{{"bytes",native.bytes},{"terrain_pages",native.terrainPages},
                    {"target_pages",native.targetPages},{"shared_pages",native.sharedPages},{"material_bytes",native.materialBytes}}},
                {"resident_geometry_bytes",resident.residentGeometry},{"resident_texture_bytes",resident.residentTextures},
                {"cluster_upload_bytes",uploads.clusterUpload},{"resident_cluster_buffer_bytes",resident.residentClusterBuffers},
                {"terrain_batch_upload_bytes",terrain.uploadBytes},
                {"terrain_batch_uploaded_pages",terrain.uploadedPages},{"terrain_batch_patched_groups",terrain.patchedGroups},
                {"terrain_batch_allocated_groups",terrain.allocatedGroups},
                {"referenced_vsg_allocation_bytes",resident.allocatorBytes},{"scene_draw_wait_ms",drawWaitMs},
                {"vsg_compile_and_upload_ms",compileMs}};
        }
    }
    pending_=std::move(candidate);
    pendingGeometryScene_=scene;
    preparedSource_=std::move(snapshot);
    pendingPaging_=pageTerrain;
}catch(const vsg::Exception& error){throw std::runtime_error("voxel display publication: "+error.message);}

bool VoxelSceneResources::mountPrepared(const earth::VoxelSceneSnapshotPtr& snapshot,bool opening) {
    if(!pending_||!snapshot)return false;
    if(useSceneGraph()?preparedSource_!=snapshot:pending_->contentRevision!=snapshot->contentRevision)return false;
    if(render::useSceneGpuPages()&&display_.node)
        renderer_.retireSceneResource(compilationRoot(display_.node,display_));
    if(opening) {
        sceneGraph_.resetPublication();
        indexedSnapshot_.reset();
        presentedSnapshot_.reset();
        sceneGraphStats_=nullptr;
        displayPublications_=0;
    }
    paging_=pendingPaging_;
    geometryScene_=std::move(pendingGeometryScene_);
    display_=std::move(*pending_);
    if(pageBudget_&&!display_.node->getObject<DeviceTargetBindings>("device-target-pages"))
        pageBudget_->select(false,0,{});
    pageViewportHidden_=false;
    gpuPageStats_=std::move(pendingGpuPageStats_);
    pending_.reset();preparedSource_.reset();
    chart_->matrix=simcore::geo::makeEnuToWorldMatrix(snapshot->anchor);
    chart_->children.clear();chart_->addChild(display_.node);
    mountRenderCommands();
    publishDrawResources();
    presentedSnapshot_=snapshot;
    mountHiddenObjects();
    if(useSceneGraph()) {
        if(!opening)++displayPublications_;
        posesNeedSync_=true;
    }
    return true;
}

void VoxelSceneResources::publishDrawResources() {
    opaqueBranches_.clear();
    if(!useSceneGraph())return;
    const bool explicitDraws=render::voxelOpaqueDrawsEnabled();
    scene_graph::DrawResourceTable published;
    const auto& previous=sceneGraph_.drawResources();
    // The display builder emits placements first, in its ID order.
    size_t index=0;
    for(const auto& [id,placement]:display_.placements) {
        auto& node=display_.node->children.at(index++);
        if(node!=placement||placement->children.empty())continue;
        if(explicitDraws) {
            auto branch=render::OpaqueLegacyBranch::create(node);
            node=branch;
            opaqueBranches_.emplace(id,std::move(branch));
        }
        const auto prior=previous.find(id);
        published.emplace(id,render::prepareVoxelDrawResources(*placement,
            prior==previous.end()?nullptr:prior->second));
    }
    sceneGraph_.publishDrawResources(std::move(published));
}

void VoxelSceneResources::refreshDrawResource(const std::string& id) {
    if(!sceneGraph_.drawResources().contains(id))return;
    sceneGraph_.replaceDrawResources(id,render::prepareVoxelDrawResources(*display_.placements.at(id)));
    if(sceneGraphStats_.contains("draw_resources")) {
        const auto version=sceneGraph_.drawResourceVersion(id).value();
        sceneGraphStats_["draw_resources"][id]={{"resource_id",version.id},{"version",version.version}};
    }
}

render::VoxelOpaqueScene VoxelSceneResources::opaqueScene() const {
    render::VoxelOpaqueScene result;
    if(!enabled_||!chart_||!presentedSnapshot_)return result;
    const auto& state=sceneGraph_.state();
    if(indexedSnapshot_!=presentedSnapshot_)return result;
    result.revision=state.revision;
    result.contentRevision=state.contentRevision;
    result.tick=state.tick;
    result.worldFromChart=chart_->matrix;
    result.objects.reserve(opaqueBranches_.size());
    for(const auto& [id,branch]:opaqueBranches_) {
        if(hiddenSwitches_.contains(id))continue;
        const auto& instance=state.objects.at(id);
        vsg::dmat4 transform;
        std::copy(instance.pose.begin(),instance.pose.end(),transform.data());
        const auto version=sceneGraph_.drawResourceVersion(id).value();
        result.objects.push_back({transform,branch,bool(instance.terrain),sceneGraph_.drawResources().at(id),
                                  version.id,version.version});
    }
    return result;
}

void VoxelSceneResources::syncSceneGraph(const earth::VoxelSceneSnapshotPtr& snapshot,bool newDisplay) {
    if(indexedSnapshot_==snapshot&&!newDisplay&&!posesNeedSync_)return;
    auto next=renderState(*snapshot);
    const auto delta=sceneGraph_.compare(next);
    auto objects=nlohmann::json::array();
    for(const auto& change:delta.objects) {
        nlohmann::json row={{"id",change.id},{"added",change.added},{"removed",change.removed},
            {"geometry",change.geometry},{"material",change.material},{"pose",change.pose}};
        if(change.geometry&&indexedSnapshot_) {
            const auto& entry=next.objects.at(change.id);
            if(entry.terrain) {
                std::vector<scene_graph::TerrainRegion> regions;
                const bool local=visitVoxelEarthDisplayChanges(indexedSnapshot_->objects.at(change.id),
                    snapshot->objects.at(change.id),[&](const auto& box) {
                        regions.push_back({box.min[0],box.min[2],box.max[0],box.max[2]});
                    });
                row["whole_terrain"]=!local;
                row["terrain_chunks"]=nlohmann::json::array();
                if(local)for(const auto chunk:scene_graph::VoxelSceneGraph::affectedChunks(*entry.terrain,regions))
                    row["terrain_chunks"].push_back({chunk.x,chunk.z});
            }
        }
        objects.push_back(std::move(row));
    }
    const auto applyPose=[&](const std::string& id,const scene_graph::SceneObject& object) {
        auto& matrix=display_.placements.at(id)->matrix;
        std::copy(object.pose.begin(),object.pose.end(),matrix.data());
    };
    if(newDisplay||posesNeedSync_) {
        for(const auto& [id,object]:next.objects)applyPose(id,object);
    } else {
        for(const auto& change:delta.objects)
            if(change.pose)applyPose(change.id,next.objects.at(change.id));
    }
    sceneGraph_.publish(std::move(next));
    indexedSnapshot_=snapshot;
    const bool rebuilt=newDisplay||posesNeedSync_;
    sceneGraphStats_={{"tick",snapshot->tick},{"revision",snapshot->revision},{"content_revision",snapshot->contentRevision},
        {"object_count",sceneGraph_.state().objects.size()},{"display_publications",displayPublications_},
        {"rebuilt_display",rebuilt},{"compiled_objects",rebuilt?display_.compiledObjects:std::vector<std::string>{}},
        {"staged_texture_bytes",rebuilt?display_.stagedTextureBytes:0},{"changes",std::move(objects)}};
    if(std::getenv("VSGRAYSIM_SCENE_GRAPH_CAPTURE")) {
        auto resources=nlohmann::json::object();
        for(const auto& [id,resource]:sceneGraph_.drawResources()) {
            const auto version=sceneGraph_.drawResourceVersion(id).value();
            resources[id]={{"resource_id",version.id},{"version",version.version}};
        }
        sceneGraphStats_["draw_resources"]=std::move(resources);
    }
    posesNeedSync_=false;
}

bool VoxelSceneResources::synchronize(const earth::VoxelSceneSnapshotPtr& snapshot) {
    if(!snapshot)return false;
    const bool mounted=mountPrepared(snapshot);
    if(!mounted&&useSceneGraph()&&preparedSource_) {
        // Discard preparation rejected by a later publication participant.
        pending_.reset();
        preparedSource_.reset();
        pendingGpuPageStats_=nullptr;
    }
    if(useSceneGraph())syncSceneGraph(snapshot,false);
    else display_.sync(*snapshot);
    presentedSnapshot_=snapshot;
    return mounted;
}

void VoxelSceneResources::setHiddenObjects(std::set<std::string> ids) {
    if(hiddenObjects_==ids)return;
    hiddenObjects_=std::move(ids);
    mountHiddenObjects();
}

void VoxelSceneResources::mountHiddenObjects() {
    if(!display_.node)return;
    const auto& ids=hiddenObjects_;
    for(auto& [group,batch]:display_.instances){
        bool changed=false;
        for(size_t i=0;i<batch.members.size();++i){
            const float scale=ids.count(batch.members[i])?0.f:1.f;
            auto& value=(*batch.visibility)[i];
            if(value.x!=scale){value=vsg::vec3(scale,scale,scale);changed=true;}
        }
        if(changed)batch.visibility->dirty();
    }
    for(const auto& [id,hide]:hiddenSwitches_) {
        for(auto& child:display_.node->children)if(child==hide) {
            child=hide->children.front().node;
            break;
        }
    }
    hiddenSwitches_.clear();
    const auto& state=presentedSnapshot_;
    if(!state)return;
    for(const auto& id:ids) {
        const auto object=state->objects.find(id);
        const auto placement=display_.placements.find(id);
        if(object==state->objects.end()||object->second.role=="terrain"||placement==display_.placements.end())continue;
        const auto branch=opaqueBranches_.find(id);
        const vsg::Node* presentation=branch==opaqueBranches_.end()
            ?static_cast<const vsg::Node*>(placement->second.get()):branch->second.get();
        for(auto& child:display_.node->children)if(child.get()==presentation) {
            auto hide=vsg::Switch::create();
            hide->addChild(false,child);
            child=hide;
            hiddenSwitches_.emplace(id,std::move(hide));
            break;
        }
    }
}
void VoxelSceneResources::prepareClusters(earth::VoxelSceneDisplay& display,const nlohmann::json& config) {
    const auto mode=std::getenv("VSGRAYSIM_CLUSTERED_RENDERING");
    if(!config.value("clustered_rendering",mode&&std::string(mode)=="1"))return;
    if(!renderer_.supportsClusteredDraws()||!renderer_.preRender()) {
        spdlog::debug("Voxel cluster draw requires a graphics queue with compute support");
        return;
    }
    if(display.node->getObject<OceanLightingBindings>("voxel-ocean-lighting"))return;
    try {
        const auto previous=std::getenv("VSGRAYSIM_SCENE_REBUILD_ALL")?nullptr:display_.clusters.get();
        earth::SurfaceClusterDisplay::TerrainPages pages;
        if(const auto* lights=display.node->getObject<TerrainLightingBindings>("voxel-earth-lighting"))
            for(const auto& [id,entry]:lights->cached)
                if(entry.geometryPages)pages.emplace(id,entry.geometryPages->draws);
        const auto* batching=std::getenv("VSGRAYSIM_TERRAIN_BATCHING");
        constexpr uint64_t mib=1024*1024;
        const auto budget=config.value("terrain_batch_budget_mib",earth::SurfaceClusterDisplay::defaultTerrainBatchBudget/mib)*mib;
        const bool terrainLod=config.value("terrain_page_lod",false);
        // Exact pool pages supply vertex data to per-page indirect selection.
        // The coarse terrain mesh still uses its existing packed LOD arena.
        const bool merge=(!geometryPool_||terrainLod)&&(!batching||std::string_view(batching)!="0");
        display.clusters=earth::SurfaceClusterDisplay::prepare(display,previous,*renderer_.sceneContext()->getOrCreateDevice(),
            renderer_.view()->viewID,pages,merge,budget,terrainLod);
    }catch(const vsg::Exception& error){spdlog::warn("Voxel cluster draw unavailable: {}",error.message);}
    catch(const std::exception& error){spdlog::warn("Voxel cluster draw unavailable: {}",error.what());}
}
void VoxelSceneResources::mountRenderCommands() {
    if (clusterCommands_) {
        clusterCommands_->children.clear();
        if(display_.clusters)clusterCommands_->addChild(enabled_,display_.clusters->commands());
    }
    if (oceanCommands_) {
        const auto* binding=display_.node->getObject<OceanLightingBindings>("voxel-ocean-lighting");
        auto commands=binding?binding->pass->commands:vsg::ref_ptr<vsg::Switch>{};
        const auto previous=oceanCommands_->children.empty()?nullptr:oceanCommands_->children.front().node.get();
        if (previous!=commands.get()) {
            oceanCommands_->children.clear();
            if (commands) {
                oceanCommands_->addChild(enabled_,commands);
                renderer_.requestCompile();
            }
        }
    }
}
void VoxelSceneResources::decorateContext(earth::VoxelSceneDisplay& display,const earth::VoxelSceneSnapshotPtr& snapshot,const VoxelSceneEnvironment& environment,
                                         bool pageTerrain,bool managed,bool showContext,const std::string& geometryScene) {
    if(snapshot->ocean) {
        auto binding=OceanLightingBindings::create();binding->pass=std::make_shared<earth::VoxelOceanDisplay>(*snapshot,!std::getenv("VSGRAYSIM_SCENE_REBUILD_ALL")&&display_.node&&display_.node->getObject<OceanLightingBindings>("voxel-ocean-lighting")?display_.node->getObject<OceanLightingBindings>("voxel-ocean-lighting")->pass.get():nullptr,renderer_.sceneContext()->getOrCreateDevice().get(),environment.clouds);
        for(const auto& [id,o]:snapshot->objects){
            if(o.surface().hasMaterialBlend)continue;
            if(o.earth&&o.body.motion=="static"&&o.parentId.empty()&&!std::getenv("VSGRAYSIM_OCEAN_REFERENCE_HYDRO"))continue;
            auto placement=display.placements.at(id);
            if(placement->children.empty())continue;
            auto group=placement->children.front().cast<vsg::StateGroup>();
            if(!group||group->children.empty())continue;
            auto draw=group->children.front().cast<vsg::VertexIndexDraw>();
            if(draw)placement->children.front()=binding->pass->object(o,draw);
        }
        auto water=vsg::Group::create();
        water->addChild(binding->pass->background);
        water->addChild(binding->pass->depthSurface);
        water->addChild(binding->pass->surface);
        water->addChild(binding->pass->spray);
        if(renderer_.hdr()) {
            auto layer=vsg::Layer::create(1,0.,water);
            layer->mask=~vsg::Mask(1);
            display.node->addChild(layer);
        } else display.node->addChild(water);
        display.node->setObject("voxel-ocean-lighting",binding);
    }
    if(!environment.surface)return;
    const auto previousLights=!std::getenv("VSGRAYSIM_SCENE_REBUILD_ALL")&&display_.node&&geometryScene==geometryScene_
        ?display_.node->getObject<TerrainLightingBindings>("voxel-earth-lighting"):nullptr;
    auto lights=TerrainLightingBindings::create();
    display.node->setObject("voxel-earth-lighting",lights);
    for(const auto& [id,o]:snapshot->objects)if((!snapshot->ocean||!std::getenv("VSGRAYSIM_OCEAN_REFERENCE_HYDRO"))&&o.earth&&o.body.motion=="static"&&o.parentId.empty()) {
        auto placement=display.placements.at(id);if(placement->children.empty())continue;
        auto group=placement->children.front().cast<vsg::StateGroup>();if(!group||group->children.empty())continue;
        auto draw=group->children.front().cast<vsg::VertexIndexDraw>();if(!draw)continue;
        const bool exactPages=render::useSceneGpuPages()&&!pageTerrain&&earth::voxelEarthTriangleBlocks(o.surface());
        const bool streamedTexture=pageTerrain;
        TerrainLightingBindings::Entry entry;
        const TerrainLightingBindings::Entry* previous=nullptr;
        if (previousLights) {
            const auto found = previousLights->cached.find(id);
            if(found!=previousLights->cached.end()&&found->second.clouds==environment.clouds.get()&&found->second.managed==managed) {
                previous=&found->second;
                if(previous->source==draw.get()&&bool(previous->pages)==streamedTexture&&
                   bool(previous->geometryPages)==exactPages)entry=*previous;
            }
        }
        if (!entry.pass) {
            entry.source = draw.get();
            entry.clouds = environment.clouds.get();
            entry.surface=o.geometry;
            entry.managed=managed;
            const bool sameAtlas=previous&&previous->surface&&(
                earth::sameVoxelEarthAtlas(*previous->surface,o.surface())||((exactPages||streamedTexture)&&
                previous->surface->imagery_width==o.surface().imagery_width&&
                previous->surface->imagery_height==o.surface().imagery_height&&
                previous->surface->anchor.lat_deg==o.surface().anchor.lat_deg&&
                previous->surface->anchor.lon_deg==o.surface().anchor.lon_deg&&
                previous->surface->anchor.alt_m==o.surface().anchor.alt_m&&
                previous->surface->anchor.heading_deg==o.surface().anchor.heading_deg&&
                previous->surface->imagery_rgba==o.surface().imagery_rgba));
            entry.atlasReused=!std::getenv("VSGRAYSIM_REFERENCE_TERRAIN_MESH")&&previous&&previous->pass&&
                bool(previous->pages)==streamedTexture&&sameAtlas;
            if(entry.atlasReused)
                entry.pass=std::make_shared<earth::TerrainCloudShadow>(*previous->pass,draw);
            else entry.pass=std::make_shared<earth::TerrainCloudShadow>(o.surface(),draw,environment.clouds,nullptr,true,streamedTexture);
            if(texturePool_&&!entry.atlasReused) {
                const auto source=entry.pass->baseColorImage();
                const auto& dataset=o.surface().source;
                const auto ticket=texturePool_->identify({dataset.empty()?geometryScene:dataset,dataset.empty()?id:std::string{},
                    0,DevicePageKind::TerrainTexture,
                    streamedTexture?TexturePageLevel::Fallback:TexturePageLevel::Whole},*source);
                if(auto pooled=texturePool_->acquire(ticket,*renderer_.viewer()))
                    entry.pass->node=bindMaterialTexture(entry.pass->node,*source,*pooled).cast<vsg::StateGroup>();
            }
            if(exactPages) {
                entry.geometryPages=std::make_shared<TerrainGeometryPages>(draw,o.surface(),
                    previous?previous->geometryPages.get():nullptr);
                entry.pass->node->children.front()=entry.geometryPages->node;
            } else if (streamedTexture) {
                const auto [x, z] = o.earth->pageSplitXZ();
                entry.pages = std::make_shared<TerrainDisplayPages>(draw, x, z, o.earth->cellSize() * 4,
                    entry.surface,entry.pass,entry.atlasReused ? previous->pages.get() : nullptr,
                    geometryPool_,geometryScene,id,texturePool_);
                entry.pass->node->children.front() = entry.pages->node();
            }
        }
        placement->children.front() = entry.pass->node;
        lights->passes.push_back(entry.pass);
        lights->cached.emplace(id, std::move(entry));
    }
    if(!showContext)return;
    std::set<const earth::VoxelEarthPatch*> seen;std::vector<vsg::dbox> windows;
    auto sameWater=[](const auto& a,const auto& b){return a&&b&&a->halfExtent==b->halfExtent&&a->seaLevel==b->seaLevel&&a->bottom==b->bottom&&a->referenceSize==b->referenceSize&&a->referenceX==b->referenceX&&a->referenceZ==b->referenceZ&&a->referenceStepX==b->referenceStepX&&a->referenceStepZ==b->referenceStepZ&&a->referenceHeights==b->referenceHeights;};
    if(bool(contextOcean_)!=bool(snapshot->ocean)||(contextOcean_&&snapshot->ocean&&!sameWater(contextOcean_,snapshot->ocean)))contextKey_.clear();contextOcean_=snapshot->ocean;
    auto key=nlohmann::json::array({environment.surface->revision,snapshot->anchor.lat_deg,snapshot->anchor.lon_deg,snapshot->anchor.alt_m,snapshot->anchor.heading_deg});
    for(const auto& [id,o]:snapshot->objects)if(o.earth&&seen.insert(o.earth.get()).second) {
        const auto box=o.earth->bounds();windows.push_back(sceneBounds(box));key.push_back({box.min.x,box.min.z,box.max.x,box.max.z});
    }
    if(snapshot->ocean&&seen.empty()){const double half=snapshot->ocean->halfExtent;windows.push_back({{-half,snapshot->ocean->bottom,-half},{half,snapshot->ocean->seaLevel,half}});key.push_back({-half,-half,half,half});}
    if(windows.empty())return;
    if(std::getenv("VSGRAYSIM_SCENE_REBUILD_ALL")||contextKey_!=key.dump()) {
        std::function<double(double,double)> sea;if(snapshot->ocean)sea=[water=snapshot->ocean](double x,double z){return water->meanSurface(x,z).x+.25;};auto node=earth::makeTerrainContextDisplay(*environment.surface,snapshot->anchor,windows,sea);
        contextNode_=node;contextKey_=key.dump();
    }
    auto contextGroup=contextNode_.cast<vsg::StateGroup>();
    if(contextGroup&&!contextGroup->children.empty()) {
        auto draw=contextGroup->children.front().cast<vsg::VertexIndexDraw>();
        if(draw) {
            std::shared_ptr<earth::TerrainCloudShadow> lighting;
            if(previousLights){const auto found=previousLights->cached.find("@context");if(found!=previousLights->cached.end()&&found->second.source==contextNode_.get()&&found->second.clouds==environment.clouds.get())lighting=found->second.pass;}
            if(!lighting) {
                auto metadata=*environment.surface;metadata.anchor=snapshot->anchor;
                lighting=std::make_shared<earth::TerrainCloudShadow>(metadata,draw,environment.clouds);
            }
            display.contextDrawable=display.node->children.size();
            lights->cached["@context"]={contextNode_.get(),environment.clouds.get(),lighting};display.node->addChild(lighting->node);lights->passes.push_back(std::move(lighting));return;
        }
    }
    display.contextDrawable=display.node->children.size();
    display.node->addChild(contextNode_);
}
nlohmann::json VoxelSceneResources::terrainAtlasReuseStats() const {
    auto result=nlohmann::json::object();
    const auto* lights=display_.node?display_.node->getObject<TerrainLightingBindings>("voxel-earth-lighting"):nullptr;
    if(lights)for(const auto& [id,entry]:lights->cached)if(entry.surface)
        result[id]=entry.atlasReused;
    return result;
}
earth::VoxelOceanDisplay* VoxelSceneResources::ocean() const {
    const auto* binding=display_.node?display_.node->getObject<OceanLightingBindings>("voxel-ocean-lighting"):nullptr;
    return binding?binding->pass.get():nullptr;
}

void VoxelSceneResources::updateTerrainLighting(const rockyenv::VoxelWeatherFrame& weather,const vsg::vec3& horizon,
                                               const vsg::vec3& zenith,bool atmosphere,const earth::VoxelOcean* ocean) {
    auto* lighting=display_.node?display_.node->getObject<TerrainLightingBindings>("voxel-earth-lighting"):nullptr;
    if(lighting)for(const auto& pass:lighting->passes)pass->update(weather,horizon,zenith,atmosphere,ocean);
}

bool VoxelSceneResources::updateView(bool visible,uint32_t priority,float terrainErrorPixels,float clusterErrorPixels) {
    clusterErrorPixels_=clusterErrorPixels;
    const bool changed=updateDevicePages(visible,priority);
    if(enabled_&&display_.clusters&&chart_&&renderer_.camera())
        display_.clusters->selectTerrainLod(display_,chart_->matrix,*renderer_.camera(),terrainErrorPixels);
    return changed;
}

void VoxelSceneResources::prepareCommands() {
    if(!chart_||!display_.node)return;
    if(!display_.node->getObject<DeviceTargetBindings>("device-target-pages"))updateTerrainDisplayPages();
    if(enabled_&&display_.clusters)
        clusterCommands_->setAllChildren(display_.clusters->update(display_,chart_->matrix,*renderer_.camera(),
                                                                   clusterErrorPixels_,renderer_.stats().serial));
}

std::vector<render::MotionInstance> VoxelSceneResources::motionInstances(const earth::VoxelSceneSnapshotPtr& scene) const {
    std::vector<render::MotionInstance> result;
    if(!scene||!chart_||!enabled_)return result;
    result.reserve(display_.drawings.size());
    const auto* lighting=display_.node?display_.node->getObject<TerrainLightingBindings>("voxel-earth-lighting"):nullptr;
    const auto* targets=display_.node?display_.node->getObject<DeviceTargetBindings>("device-target-pages"):nullptr;
    for(const auto& [id,drawing]:display_.drawings) {
        const auto object=scene->objects.find(id);
        if(object==scene->objects.end())continue;
        const auto& placement=display_.placements.at(id);
        if(placement->children.empty())continue;
        if(lighting) {
            const auto found=lighting->cached.find(id);
            if(found!=lighting->cached.end()&&found->second.geometryPages) {
                const auto& pages=found->second.geometryPages->draws;
                const auto transform=chart_->matrix*placement->matrix;
                for(size_t i=0;i<pages.size();++i)if(pages[i]) {
                    auto coarse=display_.clusters?display_.clusters->selectedTerrainLod(id,i):nullptr;
                    result.push_back({id+"/terrain-page/"+std::to_string(i),0,transform,coarse?coarse:pages[i],false});
                }
                continue;
            }
        }
        if(targets) {
            const auto it=targets->targets.find(id);
            if(it!=targets->targets.end()) {
                size_t part=0;
                for(const auto& [draw,full]:it->second->motionDraws())
                    result.push_back({id+"/part/"+std::to_string(part++),2*drawing.geometryRevision+uint64_t(full),
                        chart_->matrix*placement->matrix,draw,object->second.body.motion!="static"||bool(object->second.rotor)});
                continue;
            }
        }
        const auto group=drawing.node.cast<vsg::StateGroup>();
        if(!group||group->children.empty())continue;
        const auto draw=group->children.front().cast<vsg::VertexIndexDraw>();
        if(draw)result.push_back({id,drawing.geometryRevision,chart_->matrix*placement->matrix,draw,
                                  object->second.body.motion!="static"||bool(object->second.rotor)});
    }
    return result;
}
nlohmann::json VoxelSceneResources::terrainDisplayPageStats() const {
    auto result = nlohmann::json::object();
    const auto* lights = display_.node ? display_.node->getObject<TerrainLightingBindings>("voxel-earth-lighting") : nullptr;
    if (lights) for (const auto& [id, entry] : lights->cached) {
        if(entry.geometryPages) {
            const auto& pages=*entry.geometryPages;
            result[id]={{"geometry_pages",pages.draws.size()},{"geometry_reused_pages",pages.reused},
                {"geometry_rebuilt_pages",pages.rebuilt},{"exact_imagery_atlas_reused",entry.atlasReused}};
            if(std::getenv("VSGRAYSIM_SCENE_GRAPH_CAPTURE"))result[id]["geometry_page_versions"]=pages.versions;
        }
        if (!entry.pages) continue;
        const auto& stats = entry.pages->stats();
        result[id] = {{"visible",stats.visible}, {"resident",stats.resident}, {"loads",stats.loads},
            {"reused_resident_pages",stats.reusedResident},
            {"evictions",stats.evictions}, {"resident_geometry_bytes",stats.residentBytes},
            {"unpartitioned_geometry_bytes",stats.originalBytes},
            {"resident_texture_bytes",stats.textureBytes},{"unpartitioned_texture_bytes",stats.originalTextureBytes},
            {"texture_loads",stats.textureLoads},{"texture_evictions",stats.textureEvictions}};
    }
    return result;
}
nlohmann::json VoxelSceneResources::staticInstanceStats() const {
    size_t objects=0;
    for(const auto& [id,batch]:display_.instances)objects+=batch.members.size();
    return {{"batches",display_.instances.size()},{"objects",objects},
        {"target_draws",display_.drawings.size()+display_.instances.size()}};
}

void VoxelSceneResources::mountDevicePages(earth::VoxelSceneDisplay& candidate,const earth::VoxelSceneSnapshot& snapshot,
                                        const nlohmann::json& config,const std::string& scene) {
    const bool managed=streamDevicePages(config);
    if(!managed&&!texturePool_)return;
    auto device=renderer_.sceneContext()->getOrCreateDevice();
    if(!pageBudget_)pageBudget_=std::make_unique<render::DevicePageBudget>(*device);
    auto bindings=DeviceTargetBindings::create();
    candidate.node->setObject("device-target-pages",bindings);
    if(!managed)return;
    const auto* previous=display_.node&&scene==geometryScene_?
        display_.node->getObject<DeviceTargetBindings>("device-target-pages"):nullptr;
    for(const auto& [id,drawing]:candidate.drawings) {
        const auto& object=snapshot.objects.at(id);
        if(drawing.terrain||(object.role!="target"&&object.parentId.empty()))continue;
        auto& children=candidate.placements.at(id)->children;
        if(children.size()!=1)continue;
        std::shared_ptr<render::TargetGeometryPages> pages;
        const render::TargetGeometryPages* reusable=nullptr;
        if(previous) {
            const auto old=previous->targets.find(id);
            if(old!=previous->targets.end()) {
                reusable=old->second.get();
                if(reusable->source()==children.front())pages=old->second;
            }
        }
        if(!pages)pages=render::TargetGeometryPages::create(children.front(),*device,*pageBudget_,renderer_.view()->viewID,
            geometryPool_,scene,id,reusable);
        if(!pages)continue;
        if(std::getenv("VSGRAYSIM_TRACE_DEVICE_PAGES"))vsg::warn("device geometry target ",id);
        children.front()=pages->node();
        bindings->targets.emplace(id,std::move(pages));
    }
}

void VoxelSceneResources::prepareMaterialTextures(earth::VoxelSceneDisplay& candidate,const earth::VoxelSceneSnapshot& snapshot,
                                               const std::string& scene,bool lod) {
    if(snapshot.ocean)return;
    auto materials=TargetMaterialBindings::create();
    materials->lod=lod;
    const auto* previous=display_.node&&scene==geometryScene_?
        display_.node->getObject<TargetMaterialBindings>("target-material-pages"):nullptr;
    const auto publish=[&](const std::string& id,const vsg::StateGroup& material,vsg::ref_ptr<vsg::Node>& mounted,
                           bool allowLod) {
        const auto& object=snapshot.objects.at(id);
        const auto sources=earth::surfaceMaterialImages(material);
        if(std::none_of(sources.begin(),sources.end(),[](const auto& image){return bool(image);}))return;
        if(previous&&previous->lod==lod) {
            const auto old=previous->entries.find(id);
            if(old!=previous->entries.end()&&old->second.source==mounted&&old->second.images==sources) {
                materials->entries.emplace(id,old->second);
                mounted=old->second.active;
                return;
            }
        }
        TargetMaterialBindings::Entry entry;
        entry.source=mounted;
        entry.images=sources;
        entry.bounds=sceneBounds(object.localBounds());
        const auto& surface=object.surface();
        const auto dataset=object.provenance.value("path",std::string{});
        const auto objectKey=dataset.empty()?id:std::string{};
        const auto sourceId=dataset.empty()?scene:dataset;
        const auto mips=std::getenv("VSGRAYSIM_REFERENCE_SURFACE_FILTERING")?MaterialMipImages{sources,{},1}:
            makeMaterialMipImages(sources,surface.material_atlas_tile_texels,surface.hasMaterialBlend);
        const bool coarse=allowLod&&mips.mipLevels>1;
        earth::SurfaceMaterialImages residents;
        std::vector<VulkanTexturePagePool::Request> requests;
        std::vector<size_t> channels;
        for(size_t i=0;i<sources.size();++i)if(sources[i]) {
            const auto& image=coarse?mips.coarse[i]:mips.full[i];
            TexturePageAddress address{sourceId,objectKey,0,DevicePageKind::TargetTexture,
                coarse?TexturePageLevel::Fallback:TexturePageLevel::Whole,TexturePageChannel(i)};
            requests.push_back({texturePool_->identify(address,*image)});
            channels.push_back(i);
            if(coarse) {
                address.level=TexturePageLevel::Detail;
                auto page=texturePool_->identify(std::move(address),*mips.full[i]);
                if(!page)return;
                entry.detail[i]={std::move(page),mips.full[i]->sampler,pageBudget_->newKey()};
            }
        }
        auto images=texturePool_->acquireGroup(requests,*renderer_.viewer());
        if(images.empty())return;
        std::vector<MaterialImageBinding> replacements;
        for(size_t j=0;j<images.size();++j) {
            const auto i=channels[j];
            const auto& image=coarse?mips.coarse[i]:mips.full[i];
            residents[i]=vsg::ImageInfo::create(image->sampler,images[j]->imageView,images[j]->imageLayout);
            replacements.push_back({sources[i].get(),residents[i].get()});
        }
        entry.fallback=bindMaterialTextures(mounted,replacements);
        if(entry.fallback==mounted)return;
        mounted=entry.active=entry.fallback;
        materials->entries.emplace(id,std::move(entry));
    };
    for(const auto& [id,drawing]:candidate.drawings) {
        if(drawing.terrain)continue;
        const auto material=drawing.node.cast<vsg::StateGroup>();
        auto& children=candidate.placements.at(id)->children;
        if(material&&children.size()==1)publish(id,*material,children.front(),lod);
    }
    for(const auto& [id,drawing]:candidate.instances) {
        const auto material=drawing.node.cast<vsg::StateGroup>();
        const auto node=std::find(candidate.node->children.begin(),candidate.node->children.end(),drawing.node);
        if(material&&node!=candidate.node->children.end())publish(id,*material,*node,false);
    }
    candidate.node->setObject("target-material-pages",materials);
}

bool VoxelSceneResources::updateDevicePages(bool visible,uint32_t priority) try {
    if(!pageBudget_||!display_.node||!chart_||!presentedSnapshot_)return false;
    auto* targets=display_.node->getObject<DeviceTargetBindings>("device-target-pages");
    auto* terrain=display_.node->getObject<TerrainLightingBindings>("voxel-earth-lighting");
    auto* materials=display_.node->getObject<TargetMaterialBindings>("target-material-pages");
    auto* viewer=renderer_.viewer();
    auto* camera=renderer_.camera();
    if(!targets||!viewer||!viewer->compileManager||!camera)return false;
    auto& device=*renderer_.sceneContext()->getDevice();
    visible=enabled_&&visible;
    // A hidden view may never enter renderTick again. Drop the last CPU
    // selection here; the submitted frames retain their own fenced pins.
    if(!visible&&render::voxelOpaqueDrawsEnabled())renderer_.setVoxelOpaqueScene({});
    renderer_.pollCompletedFrames();
    if(!visible&&pageViewportHidden_)return false;
    pageViewportHidden_=!visible;
    const auto start=std::chrono::steady_clock::now();
    std::vector<render::DevicePageRequest> requests;
    struct Target {const std::string* id;render::TargetGeometryPages* pages;double coverage;size_t first,count;};
    std::vector<Target> queue;
    for(auto& [id,pages]:targets->targets) {
        const auto transform=chart_->matrix*display_.placements.at(id)->matrix;
        const auto first=requests.size();
        const auto coverage=pages->request(*camera,transform,visible&&!hiddenSwitches_.contains(id),requests);
        queue.push_back({&id,pages.get(),coverage,first,requests.size()-first});
    }
    if(terrain&&visible)for(auto& [id,entry]:terrain->cached)if(entry.pages) {
        const auto transform=chart_->matrix*display_.placements.at(id)->matrix;
        entry.pages->requestTextures(device,*pageBudget_,*camera,transform,requests);
    }
    const auto targetTextures=requests.size();
    if(materials&&visible)for(const auto& [id,entry]:materials->entries)
        if(entry.hasDetail()&&!hiddenSwitches_.contains(id)) {
            const auto transform=chart_->matrix*display_.placements.at(id)->matrix;
            const auto coverage=projectedSceneCoverage(*camera,transform,entry.bounds);
            const auto threshold=entry.active==entry.fallback?.008:.004;
            if(coverage>=threshold)for(const auto& channel:entry.detail)if(channel.page)
                requests.push_back(texturePool_->demand(channel.page,channel.key,coverage));
        }
    pageBudget_->select(visible,priority,requests);
    std::vector<vsg::ref_ptr<vsg::VertexIndexDraw>> retiredGeometry;
    const auto retire=[this,&retiredGeometry](vsg::ref_ptr<vsg::Object> node) {
        if(auto draw=node.cast<vsg::VertexIndexDraw>())retiredGeometry.push_back(std::move(draw));
        renderer_.retireSceneResource(std::move(node));
    };
    bool changed=false;
    render::TargetPageUploadAllowance upload;
    std::sort(queue.begin(),queue.end(),[](auto a,auto b){return a.coverage>b.coverage;});
    for(const auto& target:queue) {
        if(target.pages->switchPages(device,*viewer,*pageBudget_,
            std::span<const render::DevicePageRequest>(requests).subspan(target.first,target.count),upload,retire)) {
            refreshDrawResource(*target.id);
            changed=true;
        }
    }
    renderer_.retireMotionGeometry(retiredGeometry);
    if(materials) {
        const auto choices=std::span<const DevicePageRequest>(requests).subspan(targetTextures);
        bool promoted=false;
        for(auto& [id,entry]:materials->entries) {
            if(!entry.hasDetail())continue;
            std::array<const DevicePageRequest*,size_t(earth::MaterialTexture::Count)> selectedPages{};
            bool selected=true;
            for(size_t i=0;i<entry.detail.size();++i)if(entry.detail[i].page) {
                const auto choice=std::find_if(choices.begin(),choices.end(),[&](const auto& v){return v.key==entry.detail[i].key;});
                if(choice==choices.end()||!choice->selected)selected=false;
                else selectedPages[i]=&*choice;
            }
            if(selected==(entry.active!=entry.fallback))continue;
            auto next=entry.fallback;
            if(selected) {
                if(promoted)continue;
                earth::SurfaceMaterialImages residents;
                std::vector<VulkanTexturePagePool::Request> requests;
                std::vector<size_t> channels;
                for(size_t i=0;i<entry.detail.size();++i)if(selectedPages[i]) {
                    requests.push_back({entry.detail[i].page,selectedPages[i]});
                    channels.push_back(i);
                }
                auto images=texturePool_->acquireGroup(requests,*viewer,pageBudget_.get());
                if(images.empty())continue;
                std::vector<MaterialImageBinding> replacements;
                for(size_t j=0;j<images.size();++j) {
                    const auto i=channels[j];
                    residents[i]=vsg::ImageInfo::create(entry.detail[i].sampler,images[j]->imageView,images[j]->imageLayout);
                    replacements.push_back({entry.images[i].get(),residents[i].get()});
                }
                next=bindMaterialTextures(entry.source,replacements);
                promoted=true;
            }
            const auto compiled=viewer->compileManager->compile(next,sceneCompileContexts(renderer_.view()));
            if(!compiled)throw std::runtime_error("target texture binding could not compile: "+compiled.message);
            viewer->publish(compiled);
            renderer_.retireSceneResource(std::move(entry.active));
            display_.placements.at(id)->children.front()=entry.active=std::move(next);
            refreshDrawResource(id);
            changed=true;
        }
    }
    if(terrain)for(auto& [id,entry]:terrain->cached)if(entry.pages) {
        const bool replaced=visible?entry.pages->update(*viewer,*camera,chart_->matrix*display_.placements.at(id)->matrix,
                                                       retire,pageBudget_.get(),requests)
                                   :entry.pages->dropTextures(retire);
        if(replaced) {
            refreshDrawResource(id);
            changed=true;
        }
    }
    pageUpdateMs_=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    pagePeakMs_=std::max(pagePeakMs_,pageUpdateMs_);
    if(changed) {
        ++devicePageRevision_;
        renderer_.invalidateHistory();
    }
    return changed;
} catch(const vsg::Exception& error) {
    spdlog::warn("Device page update: {}",error.message);
    return false;
} catch(const std::exception& error) {
    spdlog::warn("Device page update: {}",error.what());
    return false;
}

nlohmann::json VoxelSceneResources::devicePageStats() const {
    if(!pageBudget_)return nlohmann::json::object();
    const auto usage=pageBudget_->usage();
    render::TargetPageStats geometry;
    const auto* targets=display_.node?display_.node->getObject<DeviceTargetBindings>("device-target-pages"):nullptr;
    if(targets)for(const auto& [id,pages]:targets->targets) {
        const auto& stats=pages->stats();
        geometry.pages+=stats.pages;
        geometry.streamable+=stats.streamable;
        geometry.exact+=stats.exact;
        geometry.visible+=stats.visible;
        geometry.resident+=stats.resident;
        geometry.sourceTriangles+=stats.sourceTriangles;
        geometry.fallbackTriangles+=stats.fallbackTriangles;
        geometry.fallbackBytes+=stats.fallbackBytes;
        geometry.uploadedBytes+=stats.uploadedBytes;
        geometry.uploadedPages+=stats.uploadedPages;
        geometry.largestPageBytes=std::max(geometry.largestPageBytes,stats.largestPageBytes);
        geometry.largestBatchBytes=std::max(geometry.largestBatchBytes,stats.largestBatchBytes);
        geometry.sharedMaterialBuffers+=stats.sharedMaterialBuffers;
        geometry.sharedBaseBytes+=stats.sharedBaseBytes;
        geometry.packedOnlyPages+=stats.packedOnlyPages;
        geometry.visibleBasePages+=stats.visibleBasePages;
        geometry.baseDrawCalls+=stats.baseDrawCalls;
    }
    return {{"budget_bytes",usage.budgetBytes},{"live_bytes",usage.liveBytes},{"peak_bytes",usage.peakBytes},
        {"lighting_bytes",usage.lightingBytes},{"terrain_bytes",usage.terrainBytes},{"geometry_bytes",usage.geometryBytes},
        {"pinned_bytes",usage.pinnedBytes},{"target_texture_bytes",usage.targetTextureBytes},
        {"mandatory_over_budget_bytes",usage.pinnedBytes-std::min(usage.pinnedBytes,usage.budgetBytes)},
        {"view_target_texture_bytes",usage.viewTargetTextureBytes},
        {"view_terrain_bytes",usage.viewTerrainBytes},{"view_geometry_bytes",usage.viewGeometryBytes},
        {"allocations",usage.allocations},{"releases",usage.releases},{"revision",devicePageRevision_},
        {"update_ms",pageUpdateMs_},{"peak_update_ms",pagePeakMs_},
        {"target_geometry",{{"pages",geometry.pages},{"streamable",geometry.streamable},{"exact",geometry.exact},
            {"visible_streamable",geometry.visible},{"resident",geometry.resident},{"source_triangles",geometry.sourceTriangles},
            {"fallback_triangles",geometry.fallbackTriangles},{"fallback_bytes",geometry.fallbackBytes},
            {"uploaded_bytes",geometry.uploadedBytes},{"uploaded_pages",geometry.uploadedPages},
            {"shared_material_buffers",geometry.sharedMaterialBuffers},{"packed_only_pages",geometry.packedOnlyPages},
            {"shared_base_bytes",geometry.sharedBaseBytes},{"visible_base_pages",geometry.visibleBasePages},
            {"base_draw_calls",geometry.baseDrawCalls},
            {"largest_page_bytes",geometry.largestPageBytes},{"largest_batch_bytes",geometry.largestBatchBytes}}}};
}

nlohmann::json VoxelSceneResources::geometryPoolStats() const {
    if(!geometryPool_)return nlohmann::json::object();
    const auto usage=geometryPool_->usage();
    return {{"live_pages",usage.livePages},{"live_bytes",usage.liveBytes},{"reserved_bytes",usage.reservedBytes},
        {"staging_bytes",usage.stagingBytes},{"allocated_pages",usage.allocatedPages},{"released_pages",usage.releasedPages},
        {"shared_pages",usage.sharedPages},{"uploaded_bytes",usage.uploadedBytes},{"submissions",usage.submissions},
        {"uploads_in_flight",usage.uploadsInFlight}};
}

nlohmann::json VoxelSceneResources::texturePoolStats() const {
    if(!texturePool_)return nlohmann::json::object();
    const auto usage=texturePool_->usage();
    size_t targets=0,detailed=0,detailPages=0;
    if(display_.node)if(const auto* materials=display_.node->getObject<TargetMaterialBindings>("target-material-pages")) {
        for(const auto& [id,entry]:materials->entries)if(entry.hasDetail()) {
            ++targets;
            if(entry.active!=entry.fallback) {
                ++detailed;
                detailPages+=std::count_if(entry.detail.begin(),entry.detail.end(),[](const auto& item){return bool(item.page);});
            }
        }
    }
    return {{"live_bytes",usage.liveBytes},{"allocations",usage.allocations},{"releases",usage.releases},
        {"uploaded_bytes",usage.uploadedBytes},{"shared_pages",usage.reuses},
        {"target_lod_entries",targets},{"target_detail_materials",detailed},{"target_detail_pages",detailPages},
        {"channel_upload_bytes",{{"base_color",usage.channelUploads[0]},{"normal",usage.channelUploads[1]},
                                 {"roughness_metallic",usage.channelUploads[2]},{"emission",usage.channelUploads[3]}}}};
}

void VoxelSceneResources::collectGeometryPages() {
    if(geometryPool_)geometryPool_->collect();
}

void VoxelSceneResources::updateTerrainDisplayPages() {
    if (!enabled_ || !display_.node || !chart_) return;
    auto* viewer = renderer_.viewer();
    auto* camera = renderer_.camera();
    if (!viewer || !viewer->compileManager || !camera) return;
    auto* lights = display_.node->getObject<TerrainLightingBindings>("voxel-earth-lighting");
    if (!lights) return;
    for (auto& [id, entry] : lights->cached) {
        if (!entry.pages) continue;
        const auto fallback = [&](const std::string& error) {
            spdlog::warn("Terrain page rendering for {} switched to the complete draw: {}", id, error);
            if(render::useSceneGpuPages())renderer_.retireSceneResource(entry.pages->node());
            else render::waitForSceneDraws(*viewer);
            const auto draw = entry.pages->source();
            auto compiled = viewer->compileManager->compile(draw);
            if (!compiled) throw std::runtime_error("terrain draw upload failed: " + compiled.message);
            viewer->publish(compiled);
            entry.pass->node->children.front() = draw;
            entry.pages.reset();
            refreshDrawResource(id);
        };
        try {
            std::function<void(vsg::ref_ptr<vsg::Object>)> retire;
            if(render::useSceneGpuPages())retire=[this](auto object){renderer_.retireSceneResource(std::move(object));};
            if(entry.pages->update(*viewer, *camera, chart_->matrix * display_.placements.at(id)->matrix,retire))
                refreshDrawResource(id);
        } catch (const vsg::Exception& error) {
            fallback(error.message);
        } catch (const std::exception& error) {
            fallback(error.what());
        }
    }
}


}
