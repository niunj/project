#pragma once
#pragma push_macro("slots")
#undef slots
#include <vsgraysim/earth/VoxelEquipmentRuntime.h>
#include <vsgraysim/engine/SceneReadView.h>
#include <vsgraysim/engine/Project.h>
#include <vsgraysim/world/WorldRuntime.h>
#pragma pop_macro("slots")
#include <vsgraysim/subsystems/ISubsystem.h>
#include <mutex>
#include <optional>
#include <map>
#include <chrono>
#include <vsgraysim/broker/FlightControl.h>
#include <condition_variable>
#include <deque>
#include <thread>

namespace vsgraysim {
namespace earth { class RadioValidation; }
class VoxelEquipmentProcess;
class CoastalRadarPreview;
void applyVoxelInitialPositions(earth::VoxelScene&, const nlohmann::json&);
void applyVoxelModelMaterials(earth::VoxelScene&, const nlohmann::json& bindings);
nlohmann::json voxelSceneDescriptor(earth::VoxelSceneSnapshotPtr,const std::string& archive);
// Official TimingBus source, not a display-owned demonstration. All methods
// which mutate the scene run under the host's simulation-owner lock.
class VoxelEquipmentSource final : public ISimulationSubsystem {
public:
    explicit VoxelEquipmentSource(VoxelSceneProject,rockyenv::sensor::SensorDevicePtr sharedDevice=nullptr);
    ~VoxelEquipmentSource() override;
    std::string name() const override { return "VoxelEquipmentSource"; }
    bool initialize(const nlohmann::json&) override;
    bool initialize(const nlohmann::json&, const std::function<void(earth::VoxelScene&, VoxelSceneProject&)>& prepare);
    void shutdown() override;
    void onPreTick(const TimeTick&) override {}
    void onTick(const TimeTick&) override;
    void onPostTick(const TimeTick&) override {}
    void onStart() override;
    void onStop() override;
    int tickPriority() const override { return 0; }
    void* getMutableProduct(const std::string&) override { return nullptr; }
    const void* getConstProduct(const std::string&) const override { return nullptr; }
    bool isHealthy() const override;
    nlohmann::json diagnostics() const override;
    earth::VoxelSceneSnapshotPtr snapshot() const;
    std::shared_ptr<world::WorldRuntime> worldRuntime() const {std::lock_guard lock(publicationMutex_);return world_;}
    nlohmann::json platforms() const;
    // A cloud-owning host publishes the complete Earth descriptor once its field is ready.
    void deferEarthContextToHost();
    nlohmann::json hostEarthContext() const;
    nlohmann::json equipmentVisuals(const earth::VoxelSceneSnapshot&) const;
    nlohmann::json presentationState(const earth::VoxelSceneSnapshot&) const;
    double fixedStep() const { return fixedStep_; }
    bool hasDataDemand() const;
    bool pollMeasurements();
    void flushMeasurements();
    void controlMeasurement(uint32_t id,const std::string& action,const std::string& consumer);
    nlohmann::json takeMeasurementTimings();
    void idleMeasurements();
    void servicePresentationCommands();
    bool hasPresentationControls() const;
    nlohmann::json prescribedControls() const;
    nlohmann::json stationState();
    void stationCommand(const std::string&,uint32_t,const nlohmann::json&);
    void setPrescribedCourse(uint32_t platformId,double headingDeg,double speedMps,std::optional<double> climbMps={});
    void applyWeather(const earth::SceneWeather&,uint64_t expectedRevision,const nlohmann::json& origin={});
    void setRadioValidationMode(const std::string&);
    // Serialized on the physics owner; existing atomic checkpoint format,
    // including pending events and solver state, is retained without resampling.
    void saveRecovery(const std::string& path);
private:
    void onOwner(std::function<void()>);
    void publishState();
    nlohmann::json buildEquipmentVisuals(const earth::VoxelSceneSnapshot&) const;
    void refreshEquipmentVisuals();
    void advanceSounders(const earth::VoxelSceneSnapshot& state);
    void unregisterSounders();
    struct PresentationState {
        std::shared_ptr<const void> initialVolume;
        glm::dvec3 position;
        double travel = 0.;
        PlatformPoseDemand pose;
        uint64_t revision = 0, tick = 0;
        std::string owner, lastRequest;
        std::chrono::steady_clock::time_point lease;
    };
    std::map<uint32_t,PresentationState> presentation_;
    FlightControlResult applyPresentation(const FlightControlCommand&);

    VoxelSceneProject project_;
    rockyenv::sensor::SensorDevicePtr device_;
    std::unique_ptr<earth::VoxelScene> scene_;
    std::unique_ptr<earth::VoxelEquipmentRuntime> runtime_;
    std::unique_ptr<earth::RadioValidation> radioValidation_;
    std::unique_ptr<CoastalRadarPreview> coastalRadar_;
    std::unique_ptr<VoxelEquipmentProcess> measurement_process_;
    earth::VoxelEquipmentConfig equipment_config_, authoredEquipment_;
    nlohmann::json drive_=nlohmann::json::object(), tuning_=nlohmann::json::object();
    std::set<uint32_t> registeredSounders_;
    std::map<uint32_t,std::string> sonarModes_;
    std::unique_ptr<tasks::InstanceTasks> instanceTasks_;
    std::string archiveDirectory_, archivePath_;
    std::unique_ptr<earth::VoxelLiveArchiveWriter> liveArchive_;
    nlohmann::json lastTopology_;
    uint64_t archivedContent_=0;
    std::weak_ptr<const earth::VoxelSceneSnapshot> archivedState_;
    bool archivedPaused_=true;
    std::deque<std::pair<std::string,uint64_t>> archives_;
    uint64_t archiveBytes_=0;
    double initialTime_=0, fixedStep_=.02;
    mutable std::mutex publicationMutex_;
    bool deferEarth_=false;
    std::optional<nlohmann::json> hostEarth_;
    std::shared_ptr<world::WorldRuntime> world_=std::make_shared<world::WorldRuntime>();
    nlohmann::json diagnostics_;
    struct AcousticPublication;
    std::unique_ptr<AcousticPublication> acoustics_;
    std::string error_;
    std::mutex taskMutex_;
    std::condition_variable taskWake_;
    std::deque<std::function<void()>> tasks_;
    bool stopping_=false;
    std::thread owner_;
};
}
