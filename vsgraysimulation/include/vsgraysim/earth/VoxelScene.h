#pragma once
#include <vsgraysim/earth/EarthSurface.h>
#include <vsgraysim/earth/GlassSlab.h>
#include <vsgraysim/earth/SceneWeather.h>
#include <glm/vec3.hpp>
#include <vsgraysim/earth/VoxelSpatialMath.h>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <set>
#include <future>
#include <atomic>

namespace vsgraysim::tasks { class InstanceTasks; }
namespace vsgraysim::world { struct WorldAssets; }
namespace vsgraysim::render { struct PublishedCloudVolume; }
namespace vsgraysim::earth {
class VoxelTerrain;
class VoxelTerrainPhysics;
class VoxelEarthPatch;
class VoxelOcean;
class VoxelSensorMaterials;
struct VoxelBodySettings {
    std::string motion="prescribed"; // prescribed / static / dynamic
    bool fracture=false,anchorAll=false;
    double fractureEnergyPerArea=1000.; // J/m² per face bond
    double friction=.6,restitution=.1,linearDamping=.02,angularDamping=.02;
    double ballastMassKg=0; // optional explicit point mass, separate from occupied material
    glm::dvec3 ballastPosition{};
    double crushRadius=0., crushYieldSpeed=4., crushMaxStrain=.65;
};
struct VoxelRotorDrive {
    std::string carrier;
    glm::dvec3 pivot{}; // carrier-local metres, with the rotor mesh centred at its hub
    glm::dvec3 axis{0.,1.,0.};
    double rpm=0.,phaseDeg=0.;
    double startSeconds=0.,spinUpSeconds=0.;
    bool waterJet=false;
    double stopSeconds=0.,spinDownSeconds=0.; // optional authored shutdown; zero stop means continuously driven
    double rpmAt(double seconds) const;
    double angleAt(double seconds) const; // radians
};
struct VoxelPoseKeyframe {
    double seconds;
    glm::dvec3 position;
    glm::dquat rotation{1.,0.,0.,0.};
    double loiterRadius=0.; // final key only, zero retains a stationary endpoint
};
enum class VoxelMotionResponse { None, Waves, Gusts };
struct VoxelSceneObject {
    std::string id,role;
    std::shared_ptr<const VoxelTerrain> volume;
    std::shared_ptr<const VoxelTerrainPhysics> collision;
    std::shared_ptr<const VoxelEarthPatch> earth;
    EarthSurfaceSnapshotPtr geometry;
    std::string terrainMode="voxel"; // hd (static clipped DEM) / voxel
    glm::dmat4 basePose{1.};
    glm::dvec3 velocity{};
    glm::dvec3 angularVelocity{}; // world radians/s; velocity is model-origin velocity
    VoxelBodySettings body;
    std::optional<VoxelRotorDrive> rotor;
    std::shared_ptr<const std::vector<VoxelPoseKeyframe>> poseTrack;
    VoxelMotionResponse motionResponse=VoxelMotionResponse::None;
    // Adjacent snapshots often share many static Earth support cells.
    const std::set<uint32_t>& anchors() const {
        static const std::set<uint32_t> empty;
        return anchors_?*anchors_:empty;
    }
    void replaceAnchors(std::set<uint32_t> cells) {
        anchors_=cells.empty()?nullptr:std::make_shared<const std::set<uint32_t>>(std::move(cells));
    }
    std::set<uint64_t> brokenBonds; // cell*3 + positive axis
    std::string parentId;
    uint64_t motionOriginTick=0;
    uint64_t crushedAtTick=0;
    nlohmann::json material,provenance;
    GlassSlab glassSlab;
    std::shared_ptr<const VoxelSensorMaterials> sensorMaterials;
    glm::dmat4 pose(uint64_t tick,double fixedStep) const;
    double massKg() const;
    VoxelBounds localBounds() const;
    glm::dvec3 localCentreOfMass() const;
    const EarthSurfaceSnapshot& surface() const;
private:
    std::shared_ptr<const std::set<uint32_t>> anchors_;
};
struct VoxelContact {
    std::string a,b;
    glm::dvec3 pointA{},pointB{},normalOnB{};
    double impulseNs=0,penetrationM=0;
};
/// Visit changed column spans and their geometry neighbors for the same static
/// Earth patch. Returns false if the caller must rebuild all derived data.
bool visitVoxelEarthChangedColumns(const VoxelSceneObject& before,const VoxelSceneObject& after,
                                  const std::function<void(const VoxelBounds&)>& visit);
struct VoxelSceneSnapshot {
    std::shared_ptr<const render::PublishedCloudVolume> publishedCloud; // transient display publication
    std::shared_ptr<const VoxelOcean> ocean;
    uint64_t revision=0,contentRevision=0,tick=0;
    double fixedStep=0.02;
    simcore::geo::GeoAnchor anchor;
    nlohmann::json utcOrigin={{"year",2026},{"month",9},{"day",10},{"hours_utc",4.}};
    SceneWeather weather;
    std::map<std::string,VoxelSceneObject> objects;
    glm::dvec3 gravity{0,-9.81,0};
    uint64_t nextFragment=1;
    std::vector<VoxelContact> contacts;
    nlohmann::json journal=nlohmann::json::array();
    nlohmann::json loadDiagnostics=nlohmann::json::array(); // transient preparation results, not physical/checkpoint state
    nlohmann::json scenePresentation; // transient read-only broker data, bound to tick and revision
    double sampleTime=-1.; // transient interpolated measurement state, never a checkpoint
    std::shared_ptr<const world::WorldAssets> visualAssets; // transient, excluded from physics and checkpoints
    double timeSeconds() const {return sampleTime>=0?sampleTime:double(tick)*fixedStep;}
};
using VoxelSceneSnapshotPtr=std::shared_ptr<const VoxelSceneSnapshot>;
// Read-only trajectory access also used across a process boundary. Sampling
// retains the exact existing interpolation; no consumer integrates physics.
VoxelSceneSnapshotPtr sampleVoxelSceneHistory(const std::vector<VoxelSceneSnapshotPtr>&,double);
nlohmann::json encodeVoxelSceneSnapshot(VoxelSceneSnapshotPtr);
struct VoxelSceneReader {
    std::function<VoxelSceneSnapshotPtr()> snapshot;
    std::function<VoxelSceneSnapshotPtr(double)> sample;
    std::function<std::vector<VoxelSceneSnapshotPtr>()> history;
    std::function<void(const std::string&,std::function<void(VoxelSceneSnapshotPtr)>)> addParticipant;
    std::function<void(const std::string&)> removeParticipant;
};
struct VoxelSceneHit {std::string object;double distance=0;glm::dvec3 position{},normal{};};
struct VoxelSurfaceCell {
    std::array<int,3> index;
    glm::dvec3 center;
    double size;
};
std::optional<VoxelSurfaceCell> pickVoxelSurfaceCell(const VoxelSceneObject&,const glm::dvec3& localOrigin,
                                                    const glm::dvec3& localDirection,double localRange);

/// Owner-thread edits and stepping; snapshots may be retained/read concurrently.
/// A failed transaction or publication preparation leaves state and events intact.
/// Face-bond fracture and occupied-volume Bullet bodies share this publication.
class VoxelScene {
public:
    static std::unique_ptr<VoxelScene> load(const nlohmann::json&,const std::string& documentPath={});
    struct Preparation {
        std::shared_ptr<std::atomic<bool>> cancellation=std::make_shared<std::atomic<bool>>(false);
        std::future<nlohmann::json> document;
        Preparation()=default;Preparation(Preparation&&)=default;Preparation& operator=(Preparation&&)=delete;
        ~Preparation(){if(cancellation)cancellation->store(true);}
    };
    struct ImportPreparation {
        std::shared_ptr<std::atomic<bool>> cancellation=std::make_shared<std::atomic<bool>>(false);
        std::future<VoxelSceneSnapshotPtr> snapshot;
        ImportPreparation()=default;ImportPreparation(ImportPreparation&&)=default;
        ~ImportPreparation(){if(cancellation)cancellation->store(true);}
    };
    static ImportPreparation prepareImportAsync(const nlohmann::json&,unsigned timeoutMs=300000);
    static Preparation prepareFileAsync(const std::string& path,unsigned timeoutMs=300000);
    static std::unique_ptr<VoxelScene> open(const std::string& path);
    ~VoxelScene();
    VoxelSceneSnapshotPtr snapshot() const;
    VoxelSceneSnapshotPtr sample(double simulationSeconds) const;
    std::vector<VoxelSceneSnapshotPtr> history() const;
    bool paused() const;
    void setPaused(bool);
    /// Paused authoring. Includes terrain_brush, voxel_boolean, visual_paint and sensor_paint.
    void edit(const nlohmann::json& commands,uint64_t expectedRevision,VoxelSceneSnapshotPtr prepared={});
    // Undo a paused authoring transaction using its pre-edit snapshot.
    void restoreAuthored(VoxelSceneSnapshotPtr,uint64_t expectedRevision);
    /// Commit immutable assets prepared off-thread into the existing paused world.
    void importPrepared(VoxelSceneSnapshotPtr,uint64_t expectedRevision);
    /// Future tick: damage, settle, fracture (face-bond plane), or impulse.
    uint64_t schedule(const nlohmann::json& event);
    void cancel(uint64_t sequence);
    struct Advance {
        uint64_t steps=0,pendingSteps=0,events=0,crushedBodies=0;
        double buoyancyMs=0,waterDragMs=0,waterMs=0,crushMs=0;
        double damageCarveMs=0, damageVolumeMs=0, topologyRefreshMs=0, collisionRefreshMs=0;
        double terrainBvhMs=0;
        size_t terrainBvhRebuilt=0,terrainBvhReused=0;
        double terrainMeshMs=0,terrainMeshStitchMs=0;
        size_t terrainMeshRebuilt=0,terrainMeshReused=0;
    };
    Advance advanceTo(double absoluteSimulationSeconds,uint32_t stepBudget=8);
    using MotionStep=std::function<void(const VoxelSceneSnapshot&,VoxelSceneSnapshot&)>;
    Advance advanceTo(double absoluteSimulationSeconds,uint32_t stepBudget,tasks::InstanceTasks* executor,
                      const MotionStep& motion={});
    /// May throw to reject a candidate, e.g. if a render/sensor build fails.
    /// Prepare resources only; mount them after observing snapshot().revision.
    void setPreparePublication(std::function<void(VoxelSceneSnapshotPtr)>);
    void addPublicationParticipant(const std::string& key,std::function<void(VoxelSceneSnapshotPtr)>);
    void removePublicationParticipant(const std::string& key);
    std::optional<VoxelSceneHit> rigidRaycast(const glm::dvec3&,const glm::dvec3&,double);
    nlohmann::json checkpoint() const;
    nlohmann::json checkpointForWorker() const;
    void saveCheckpoint(const std::string& path) const;
    std::optional<VoxelSceneHit> raycast(const glm::dvec3& origin,const glm::dvec3& direction,double distance) const;
private:
    friend class VoxelLiveArchiveReader;
    struct LiveGeometry;
    static std::unique_ptr<VoxelScene> load(const nlohmann::json&,const std::string&,const LiveGeometry*);
    nlohmann::json checkpoint(bool shareVolumes) const;
    VoxelScene();
    struct Impl;std::unique_ptr<Impl> impl_;
};
VoxelSceneReader readVoxelScene(VoxelScene&);
std::optional<VoxelSceneHit> raycastVoxelScene(const VoxelSceneSnapshot&,const glm::dvec3&,const glm::dvec3&,double,
    bool terrainOnly=false,std::string_view objectId={});
}
