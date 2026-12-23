#pragma once
#include <rocky_env/SensorDevice.h>
#include <rocky_env/DynamicScene.h>
#include <rocky_env/SensorMaterial.h>
#include <rocky_env/SensorApi.h>
namespace rockyenv::sensor { struct SensorCloudSource; }
#include <simcore/SensorRuntime.h>
#include <functional>
#include <optional>
#include <memory>
namespace rockyenv::sensor {
struct GpuSensorSpec {
    uint32_t id=0;
    SensorProfile profile;
    double period_seconds=1.0/60.0;
    std::optional<RadarChainParams> radar;
    bool echo_only=false; // SAR acquisition: raw echo, no fabricated focused image
    ProductStage output=ProductStage::Image;
};
struct PulseWeather {
    float startM=0,endM=0,dbKm=0,rmsAtOneM=0,phase=0;
};
struct GpuAperture {
    glm::dvec3 position{},forward{0,0,-1},up{0,1,0};
    PulseWeather precipitation{};
};
struct GpuMeasurementProduct {
    uint32_t sensor_id=0,width=0,height=0;
    uint64_t frame_id=0;
    double start_time=0,end_time=0;
    ProductStage stage=ProductStage::Image;
    bool coherent=false,echo_only=false;
    double sample_rate_hz=0,prf=0,carrier_hz=0,range_min_m=0;
    std::vector<float> rgba;
    std::vector<float> cameraRaw;
    std::vector<float> cameraAperture;
    std::vector<std::complex<float>> iq;
    std::vector<glm::vec4> terrain_footprint; // scene-local delta from center pulse, relative power
};
/// Device-owned offscreen backend for all registered sensor instances. Each
/// measurement/pulse updates scene truth and executes its own shader resources.
/// Host products own their data; completion fences precede every reuse/readback.
class GpuSensorRuntime {
public:
    using Truth=std::function<void(uint32_t,double,GpuAperture&,std::vector<glm::dmat4>&,std::vector<bool>&)>;
    using Environment=std::function<EnvAnswer(uint32_t,double,const BandSpec&)>;
    using Sink=std::function<void(GpuMeasurementProduct&&)>;
    GpuSensorRuntime();
    ~GpuSensorRuntime();
    /// Bind a version controlled cloud scene before initialize. The owner
    /// must fence cloud evolution before advancing measurements and provide
    /// the field at their acquisition time; live preview state is not truth.
    void retune(const GpuSensorSpec&);
    void setVoxelCloud(std::shared_ptr<SensorCloudSource>);
    void initialize(const std::vector<SceneInstance>&,const std::vector<RadarMaterial>&,
                    const std::vector<GpuSensorSpec>&,bool validation=false,rockyenv::sensor::SensorDevicePtr shared_device=nullptr,
                    const SensorTextures* textures=nullptr);
    using SceneBuilder = std::function<void(GpuSensorRuntime&, const std::vector<SceneInstance>&,
                                             const std::vector<RadarMaterial>&)>;
    SceneBuilder captureSceneBuilder() const;
    using TexturedSceneBuilder=std::function<void(GpuSensorRuntime&,const std::vector<SceneInstance>&,
        const std::vector<RadarMaterial>&,const SensorTextures*)>;
    TexturedSceneBuilder captureTexturedSceneBuilder(bool reuse=true,std::function<bool(uint32_t)> demand={}) const;
    uint64_t rejectedSceneWindows()const{return rejected_scene_windows_;}
    void swap(GpuSensorRuntime& other) noexcept;
    void replaceScene(const std::vector<SceneInstance>&,const std::vector<RadarMaterial>&,
                      const SensorTextures* textures=nullptr);
    void advanceTo(double time,const Truth&,const Environment&,const Sink&,
                   const std::function<bool(uint32_t)>& enabled={}, double sceneValidFrom=0);
    const std::string& deviceName() const;
    bool hardwareRayTracing() const;
    // Single-receiver graphs only. Zero means automatic. Profiling is opt-in.
    // maxQueues is capped by available queues. Set strips explicitly to
    // override whole-image hardware ray tracing. A sink may swap a previous
    // RGBA vector back into the product, or keep the delivered result.
    struct TaskPolicy {uint32_t strips=0, maxQueues=0; bool profile=false;};
    struct TaskSample {
        uint32_t strips{},queues{},submissions{};
        double refitMs{},traceJoinMs{},resolveMs{},transferMs{},submitMs{},hostCopyMs{};
    };
    void setTaskPolicy(TaskPolicy);
    std::optional<TaskSample> lastTaskSample() const;
    struct SceneBuildStatistics {
        SceneResourceStats resources;
        double resourcesMs=0,accelerationSubmitMs=0,graphsMs=0;
        bool hardware=false;
    };
    SceneBuildStatistics sceneBuildStatistics()const;
    struct Statistics {
        uint64_t graphSubmissions=0,readbackBatches=0,measurements=0;
        uint64_t stationaryCpis=0,dynamicCpis=0,multiEquipmentBatches=0;
        uint32_t maxBatchSize=0,lastProducts=0;
        bool batching=true;
        uint64_t graphTasks=0,queueSubmissions=0,traceStrips=0,sharedRefits=0;
        uint32_t peakQueues=0;
    };
    const Statistics& statistics()const{return statistics_;}
private:
    Statistics statistics_;
    uint64_t rejected_scene_windows_=0;
    simcore::SensorRuntime clock_; // Owner-thread cadence survives scene replacement.
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
