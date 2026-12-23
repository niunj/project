#pragma once
#include <vsgraysim/engine/Project.h>
#include <optional>
#include <vsgraysim/earth/SceneAcoustics.h>

namespace vsgraysim::world {class WorldRuntime;}
namespace rockyenv::sensor {class SensorDevice;}
namespace vsgraysim::engine {
class IPlatformControl {
public:
    virtual ~IPlatformControl()=default;
    virtual Json platforms() const=0;
    virtual bool hasPresentationControls() const=0;
    virtual Json equipmentVisuals(const earth::VoxelSceneSnapshot&) const=0;
    virtual Json presentationState(const earth::VoxelSceneSnapshot&) const=0;
    virtual Json prescribedControls() const=0;
    virtual Json stationState() const=0;
    virtual void stationCommand(const std::string&,uint32_t,const Json&)=0;
    virtual void setPrescribedCourse(uint32_t platform,double headingDeg,double speedMps,std::optional<double> climbMps={})=0;
    virtual void servicePresentationCommands()=0;
};
class IDiagnostics {
public:
    virtual ~IDiagnostics()=default;
    virtual Json diagnostics() const=0;
    virtual Json takeMeasurementTimings()=0;
};

// Single owner. Scheduling, network leases and IPC stay in the host.
// The callback observes the completed world before the bus returns to pause.
class IRunService : public IWorldReader, public IPlatformControl, public IDiagnostics {
public:
    virtual std::shared_ptr<const world::WorldRuntime> worldRuntime() const=0;
    virtual double fixedStep() const=0;
    virtual void setPaused(bool)=0;
    virtual bool tick(bool keepRunning,const std::function<void(Snapshot)>& afterStep={})=0;
    virtual void stop()=0;
    virtual bool pollMeasurements()=0;
    virtual void idleMeasurements()=0;
    virtual void controlMeasurement(uint32_t id,const std::string& action,const std::string& consumer)=0;
    virtual void applyWeather(const earth::SceneWeather&,uint64_t expectedRevision,const nlohmann::json& origin={})=0;
    virtual void setRadioValidationMode(const std::string&)=0;
    virtual void deferEarthContextToHost()=0;
    virtual Json hostEarthContext() const=0;
    struct Checkpoint { uint64_t tick; double drainMs, writeMs; };
    virtual Checkpoint saveRecovery(const std::string& path)=0;
};
using PrepareRun=std::function<void(earth::VoxelScene&,VoxelSceneProject&)>;
std::unique_ptr<IRunService> createRun(VoxelSceneProject,const Json& options,const PrepareRun& prepare={},
                                      std::shared_ptr<const rockyenv::sensor::SensorDevice> device={});

struct EnvironmentSample {
    uint64_t tick;
    double seconds;
    std::optional<earth::SceneWeatherState> weather;
    std::shared_ptr<const earth::VoxelOcean> ocean;
    std::shared_ptr<const render::PublishedCloudVolume> clouds;
};
class IEnvironmentReader {
public:
    virtual ~IEnvironmentReader()=default;
    virtual EnvironmentSample sample(const earth::VoxelSceneSnapshot&) const=0;
};
const IEnvironmentReader& environmentReader();

struct AcousticSample { earth::AcousticReading reading; Json report; };
class IAcousticListener {
public:
    virtual ~IAcousticListener()=default;
    virtual AcousticSample sample(const earth::VoxelSceneSnapshot&,const Json& presentation,
        const std::string& epoch,const std::string& probe,glm::dvec3 position,glm::dvec3 velocity)=0;
};
std::unique_ptr<IAcousticListener> createListener();
}
