#pragma once
#include <rocky_env/GpuSensorRuntime.h>
#include <span>

namespace rockyenv::sensor {
// Interactive inspection of an already selected simulation tick. No scheduler
// advance or presentation window is required to read any acquisition stage.
class NativeSensorPreview {
public:
    explicit NativeSensorPreview(SensorDevicePtr device={});
    ~NativeSensorPreview();
    void rebuild(const SensorProfile&,const std::vector<SceneInstance>&,
                 const std::vector<RadarMaterial>&,const SensorTextures&);
    // Keep the surface descriptors, acceleration structure and G-buffer.
    // Caller has verified identity of the immutable world publication.
    bool rebindCamera(const SensorProfile&);
    void setTransforms(const std::vector<glm::dmat4>&,const std::vector<bool>&);
    void setSensorView(const glm::dmat4&,const glm::dmat4&,const glm::dvec3&,double,double,double,double);
    void setEnv(const EnvAnswer&);
    void updateSkyMap(std::span<const float>);
    void setSpectralEnvironment(float,float,float,float,float);
    void setSpectralCloudReference(bool);
    void setNativeCloudField(const float*,const float*,uint32_t);
    void setCloudVolume(float,float,float,float,float,float,float,float,float,float,float);
    void setSceneOceanSpectrum(const float*,uint32_t,float,float);
    void setSceneOceanWakes(const float*,uint32_t);
    void setOceanFoam(const float*,uint32_t,float,float,float);
    void setExhaustMedia(const float*,uint32_t);
    void render(float seed);
    std::vector<double> gpuStageMilliseconds() const;
    void read(ProductStage,std::vector<float>&);
    bool readWindow(std::array<float,4>&);
    bool readLongRaw(std::vector<float>&);
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
