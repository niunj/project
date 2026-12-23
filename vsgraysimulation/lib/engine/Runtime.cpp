#include <vsgraysim/engine/Runtime.h>
#include <vsgraysim/broker/VoxelEquipmentSource.h>
#include <vsgraysim/kernel/TimingBus.h>
#include <chrono>

namespace vsgraysim::engine {
namespace {
class Projects final : public IProjectService {
public:
    VoxelSceneProject open(const std::string& topic) const override {return VoxelSceneProject::open(topic);}
    void applyLayout(earth::VoxelScene& world,const Json& positions,const Json& bindings) const override {
        applyVoxelInitialPositions(world,positions);
        applyVoxelModelMaterials(world,bindings);
    }
    Json inspect(const std::string& path) const override {return earth::VoxelScenePackage::inspect(path);}
    Json publish(const std::string& path,const Json& topic) const override {
        return earth::VoxelScenePackage::save(path,topic,topic.at("checkpoint"));
    }
};
class Run final : public IRunService {
    std::shared_ptr<VoxelEquipmentSource> source;
    TimingBus bus;
public:
    Run(VoxelSceneProject project,const Json& options,const PrepareRun& prepare,rockyenv::sensor::SensorDevicePtr device)
        : source(std::make_shared<VoxelEquipmentSource>(std::move(project),std::move(device))) {
        if(!source->initialize(options,prepare))throw std::runtime_error(source->diagnostics().dump());
        bus.configureFixedStep(source->fixedStep(),1);
        bus.registerSubsystem(source,0);
        if(!bus.initialize())throw std::runtime_error("worker timing bus initialization failed");
        bus.start();
        bus.setPaused(true);
    }
    ~Run() override {if(bus.isRunning())bus.stop();}
    std::shared_ptr<const world::WorldRuntime> worldRuntime() const override {return source->worldRuntime();}
    void setPaused(bool value) override {
        if(!value&&!bus.isRunning())bus.start();
        bus.setPaused(value);
        source->worldRuntime()->setPaused(value);
    }
    bool tick(bool keepRunning,const std::function<void(Snapshot)>& afterStep) override {
        setPaused(false);
        try {
            if(!bus.tick()||!source->isHealthy()){setPaused(true);return false;}
            if(afterStep)afterStep(snapshot());
            setPaused(!keepRunning);
            return true;
        }catch(...){
            setPaused(true);
            throw;
        }
    }
    void stop() override {bus.stop();source->worldRuntime()->setPaused(true);}
    double fixedStep() const override {return source->fixedStep();}
    Snapshot snapshot() const override {return source->snapshot();}
    Json platforms() const override {return source->platforms();}
    bool hasPresentationControls() const override {return source->hasPresentationControls();}
    Json equipmentVisuals(const earth::VoxelSceneSnapshot& state) const override {return source->equipmentVisuals(state);}
    Json presentationState(const earth::VoxelSceneSnapshot& state) const override {return source->presentationState(state);}
    Json diagnostics() const override {return source->diagnostics();}
    Json prescribedControls() const override {return source->prescribedControls();}
    Json stationState() const override {return source->stationState();}
    void stationCommand(const std::string& op,uint32_t id,const Json& args) override {source->stationCommand(op,id,args);}
    void setPrescribedCourse(uint32_t id,double heading,double speed,std::optional<double> climb) override {
        source->setPrescribedCourse(id,heading,speed,climb);
    }
    void servicePresentationCommands() override {source->servicePresentationCommands();}
    void applyWeather(const earth::SceneWeather& w,uint64_t revision,const Json& origin) override {source->applyWeather(w,revision,origin);}
    void setRadioValidationMode(const std::string& mode) override {source->setRadioValidationMode(mode);}
    void deferEarthContextToHost() override {source->deferEarthContextToHost();}
    Json hostEarthContext() const override {return source->hostEarthContext();}
    bool pollMeasurements() override {return source->pollMeasurements();}
    void idleMeasurements() override {source->idleMeasurements();}
    void controlMeasurement(uint32_t id,const std::string& action,const std::string& consumer) override {source->controlMeasurement(id,action,consumer);}
    Json takeMeasurementTimings() override {return source->takeMeasurementTimings();}
    Checkpoint saveRecovery(const std::string& path) override {
        using Clock=std::chrono::steady_clock;
        using Ms=std::chrono::duration<double,std::milli>;
        const auto drain=Clock::now();
        source->flushMeasurements();
        const auto begin=Clock::now();
        source->saveRecovery(path);
        const auto end=Clock::now();
        return {snapshot()->tick,Ms(begin-drain).count(),Ms(end-begin).count()};
    }
};
class Environment final : public IEnvironmentReader {
public:
    EnvironmentSample sample(const earth::VoxelSceneSnapshot& scene) const override {
        EnvironmentSample out{scene.tick,scene.timeSeconds(),{},scene.ocean,scene.publishedCloud};
        if(scene.weather.enabled)out.weather=scene.weather.sample(out.seconds);
        return out;
    }
};
class Listener final : public IAcousticListener {
    earth::SceneAcoustics solver;
    earth::AcousticMeter meter;
    std::string key,generation;
    double previous=-1.;
public:
    AcousticSample sample(const earth::VoxelSceneSnapshot& scene,const Json& data,
            const std::string& epoch,const std::string& probe,glm::dvec3 pos,glm::dvec3 velocity) override {
        solver.ingest(scene,data,epoch);
        auto reading=solver.listen(scene,pos,velocity);
        const auto time=scene.timeSeconds();
        if(key!=probe||generation!=epoch||time<previous){meter={};key=probe;generation=epoch;}
        previous=time;
        meter.observe(time,reading);
        auto report=reading.encode();
        report.update(meter.encode());
        report["sample_s"]=time;
        report["probe"]=probe;
        return {std::move(reading),std::move(report)};
    }
};
}
const IProjectService& projects(){static const Projects service;return service;}
std::unique_ptr<IRunService> createRun(VoxelSceneProject project,const Json& options,const PrepareRun& prepare,
                                       rockyenv::sensor::SensorDevicePtr device){
    return std::make_unique<Run>(std::move(project),options,prepare,std::move(device));
}
const IEnvironmentReader& environmentReader(){static const Environment service;return service;}
std::unique_ptr<IAcousticListener> createListener(){return std::make_unique<Listener>();}
}
