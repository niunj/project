#pragma once
#include <vsgraysim/earth/VoxelSceneDisplay.h>
#include <QTimer>
#include "IViewportFeature.h"
#include <QMetaObject>
#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/earth/LocalIrradiance.h>
#include <vsgraysim/earth/LocalReflection.h>
#include <vsg/nodes/Switch.h>
#include <optional>
#include <set>
#include <map>
namespace vsgraysim::render { class VoxelSceneResources; }
namespace vsgraysim::viewport3d {
/// Versioned voxel scene in its own geodetic chart. Runtime edits remain on
/// the GUI owner thread; sensors may pin immutable runtime snapshots.
class VoxelSceneFeature final : public IViewportFeature {
public:
    static constexpr const char* kId="voxel_scene";
    const char* id() const override {return kId;}
    void configure(const nlohmann::json&) override;
    nlohmann::json saveState() const override;
    void onAttach(ViewportContext&) override;
    void onDetach(ViewportContext&) override;
    void onFrame(ViewportContext&,const FrameTick&) override;
    void prepareFrame(const FrameTick&);
    void enableCompatibility();
    bool preparingScene() const { return preparing_.has_value(); }
    void preferNativeScene(bool on) { preferNativeScene_=on; }
    void updateCompatibilityEnvironment(const FrameTick&);
    void setEnabled(bool) override;
    earth::VoxelScene* runtime() const {return runtime_.get();}
    // Read-only simulation publication. No local dynamics are constructed or
    // advanced in this mode; callers bind snapshots on the viewport thread.
    void bindSnapshot(earth::VoxelSceneSnapshotPtr,nlohmann::json presentation=nlohmann::json::array(),
        nlohmann::json equipmentVisuals=nlohmann::json::object());
    void setExternalCamera(const nlohmann::json&, bool initial=false);
    const nlohmann::json& presentation() const {return presentation_;}
    const nlohmann::json& equipmentVisuals() const {return equipmentVisuals_;}
    const nlohmann::json& radioValidation() const {return radioValidation_;}
    uint64_t equipmentVisualGeneration() const {return equipmentVisualGeneration_;}
    void setEquipmentVisuals(nlohmann::json);
    void setPresentationHiddenObjects(std::set<std::string>);
    earth::VoxelSceneSnapshotPtr snapshot() const {return runtime_?runtime_->snapshot():external_;}
    earth::VoxelSceneSnapshotPtr presentedSnapshot() const;
    const earth::VoxelSceneDisplay& display()const;
    // Exclude only the active cockpit's exterior in this viewport. The
    // authoritative snapshot, sensors and all other views are unaffected.
    void setCockpitOwnship(const std::string& objectId);
    bool cockpitOwnshipHidden() const;
    nlohmann::json terrainDisplayPageStats() const;
    nlohmann::json staticInstanceStats() const;
    nlohmann::json terrainAtlasReuseStats() const;
    nlohmann::json localIrradianceStats() const;
    void updateDevicePages();
    uint64_t devicePageRevision() const;
    nlohmann::json devicePageStats() const;
    nlohmann::json geometryPoolStats() const;
    nlohmann::json texturePoolStats() const;
    nlohmann::json localReflectionStats() const;
    void setLocalLightingResident(bool);
    bool localLightingRefreshing() const {
        return (localIrradiance_&&localIrradiance_->refreshing())||(localReflection_&&localReflection_->refreshing());
    }
    const nlohmann::json& sceneGraphStats() const;
    const nlohmann::json& gpuPageStats() const;
    const std::string& lastError() const {return lastError_;}
private:
    void load(const nlohmann::json&,const nlohmann::json* prepared=nullptr);
    std::optional<earth::VoxelScene::Preparation> preparing_;
    nlohmann::json preparingConfig_;
    void prepare(earth::VoxelSceneSnapshotPtr,bool force=false,const nlohmann::json* renderConfig=nullptr);
    void synchronize();
    void ensureCompatibilityLighting();
    void synchronizeCompatibility(const earth::VoxelSceneSnapshotPtr&);
    void synchronizeRadioValidation(const earth::VoxelSceneSnapshot&,bool mount);
    void mountCockpitOwnship();
    void synchronizeTerrainQuery();
    QTimer pagePoll_;
    QMetaObject::Connection pageActivity_,pageTimeout_;
    nlohmann::json config_=nlohmann::json::object();
    ViewportContext* context_=nullptr;
    vsg::dmat4 modelToWorld_;
    render::VoxelSceneResources* resources_=nullptr;
    QMetaObject::Connection terrainPageRecord_;
    std::unique_ptr<earth::VoxelScene> runtime_;
    earth::VoxelSceneSnapshotPtr external_;
    nlohmann::json environmentUtc_;
    std::unique_ptr<earth::LocalIrradiance> localIrradiance_;
    std::unique_ptr<earth::LocalReflection> localReflection_;
    std::string ownshipId_;
    std::set<std::string> hiddenPresentation_;
    nlohmann::json presentation_=nlohmann::json::array();
    nlohmann::json equipmentVisuals_=nlohmann::json::object();
    nlohmann::json radioValidation_;
    vsg::ref_ptr<vsg::Node> radioOverlay_;
    uint64_t equipmentVisualGeneration_=0;
    vsg::ref_ptr<vsg::Switch> holder_;
    double targetSeconds_=0.,timeScale_=1.;
    std::string lastError_;
    std::shared_ptr<IGeoTerrainQuery> terrainQuery_;
    bool legacyOceanSuppressed_=false,legacyOceanWasEnabled_=false;
    bool preferNativeScene_=false, compatibilityOpening_=false, compatibilityStale_=false;
};
}
