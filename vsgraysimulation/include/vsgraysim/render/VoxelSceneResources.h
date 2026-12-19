#pragma once

#include <vsgraysim/earth/VoxelSceneDisplay.h>
#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/render/DevicePageBudget.h>
#include <vsgraysim/render/VulkanSceneRenderer.h>
#include <vsgraysim/scene_graph/VoxelSceneGraph.h>
#include <vsg/nodes/Switch.h>
#include <optional>
#include <set>

namespace vsgraysim::earth { class VoxelOceanDisplay; }
namespace rockyenv { struct VoxelWeatherFrame; }

namespace vsgraysim::render {

struct VoxelSceneEnvironment {
    earth::EarthSurfaceSnapshotPtr surface;
    std::shared_ptr<rockyenv::CloudGpuResources> clouds;
    bool showContext=false;
};

// One publication owner per render view. The viewer supplies camera and
// publication inputs, while this layer owns preparation, visibility and pages.
class VoxelSceneResources {
public:
    explicit VoxelSceneResources(VulkanSceneRenderer&);
    void attach();
    void detach();
    void setEnabled(bool);
    static bool streamDevicePages(const nlohmann::json&);
    bool needsPreparation(const earth::VoxelSceneSnapshot&) const;
    bool needsTerrainBindings(const nlohmann::json&) const;
    void prepare(earth::VoxelSceneSnapshotPtr candidate,const VoxelSceneEnvironment&,const nlohmann::json&,
                 bool force=false,bool opening=false);
    bool mountPrepared(const earth::VoxelSceneSnapshotPtr&,bool opening=false);
    bool synchronize(const earth::VoxelSceneSnapshotPtr&);
    void setHiddenObjects(std::set<std::string>);
    bool isHidden(const std::string& id) const { return hiddenSwitches_.contains(id); }
    bool updateView(bool visible,uint32_t priority,float terrainErrorPixels,float clusterErrorPixels);
    void prepareCommands();
    VoxelOpaqueScene opaqueScene() const;
    std::vector<MotionInstance> motionInstances(const earth::VoxelSceneSnapshotPtr&) const;
    const earth::VoxelSceneDisplay& display() const { return display_; }
    const earth::VoxelSceneSnapshotPtr& snapshot() const { return presentedSnapshot_; }
    vsg::MatrixTransform* chart() const { return chart_.get(); }
    bool enabled() const { return enabled_; }
    earth::VoxelOceanDisplay* ocean() const;
    void updateTerrainLighting(const rockyenv::VoxelWeatherFrame&,const vsg::vec3&,const vsg::vec3&,
                               bool atmosphere,const earth::VoxelOcean*);
    nlohmann::json terrainAtlasReuseStats() const;
    nlohmann::json terrainDisplayPageStats() const;
    nlohmann::json staticInstanceStats() const;
    nlohmann::json devicePageStats() const;
    nlohmann::json geometryPoolStats() const;
    nlohmann::json texturePoolStats() const;
    void collectGeometryPages();
    uint64_t devicePageRevision() const { return devicePageRevision_; }
    const nlohmann::json& sceneGraphStats() const { return sceneGraphStats_; }
    const nlohmann::json& gpuPageStats() const { return gpuPageStats_; }
private:
    void mountRenderCommands();
    void publishDrawResources();
    void mountHiddenObjects();
    void refreshDrawResource(const std::string&);
    void syncSceneGraph(const earth::VoxelSceneSnapshotPtr&,bool newDisplay);
    void decorateContext(earth::VoxelSceneDisplay&,const earth::VoxelSceneSnapshotPtr&,const VoxelSceneEnvironment&,
                         bool pageTerrain,bool managed,bool showContext,const std::string& geometryScene);
    void prepareClusters(earth::VoxelSceneDisplay&,const nlohmann::json&);
    void mountDevicePages(earth::VoxelSceneDisplay&,const earth::VoxelSceneSnapshot&,const nlohmann::json&,const std::string&);
    void prepareMaterialTextures(earth::VoxelSceneDisplay&,const earth::VoxelSceneSnapshot&,const std::string&,bool lod);
    bool updateDevicePages(bool visible,uint32_t priority);
    void updateTerrainDisplayPages();

    VulkanSceneRenderer& renderer_;
    earth::VoxelSceneDisplay display_;
    std::optional<earth::VoxelSceneDisplay> pending_;
    earth::VoxelSceneSnapshotPtr preparedSource_,indexedSnapshot_,presentedSnapshot_;
    scene_graph::VoxelSceneGraph sceneGraph_;
    vsg::ref_ptr<vsg::Switch> oceanCommands_,clusterCommands_;
    vsg::ref_ptr<vsg::MatrixTransform> chart_;
    std::map<std::string,vsg::ref_ptr<OpaqueLegacyBranch>> opaqueBranches_;
    std::map<std::string,vsg::ref_ptr<vsg::Switch>> hiddenSwitches_;
    std::set<std::string> hiddenObjects_;
    std::string contextKey_,geometryScene_,pendingGeometryScene_;
    std::shared_ptr<const earth::VoxelOcean> contextOcean_;
    vsg::ref_ptr<vsg::Node> contextNode_;
    std::unique_ptr<DevicePageBudget> pageBudget_;
    std::shared_ptr<class VulkanGeometryPagePool> geometryPool_;
    std::shared_ptr<class VulkanTexturePagePool> texturePool_;
    nlohmann::json sceneGraphStats_,pendingGpuPageStats_,gpuPageStats_;
    uint64_t displayPublications_=0,devicePageRevision_=0;
    double pageUpdateMs_=0.,pagePeakMs_=0.;
    bool posesNeedSync_=false,pageViewportHidden_=false,enabled_=true;
    bool paging_=false,pendingPaging_=false;
    float clusterErrorPixels_=.65f;
};

}
