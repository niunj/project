#pragma once
#include <cstdint>
#include <vector>
#include <glm/vec3.hpp>

#include <rocky_env/SensorDevice.h>
namespace vsgraysim {
class AtmosphereModel;
class SceneBuilder;
struct CrossInductionPath {
    glm::dvec3 tx_pos;
    glm::dvec3 rx_pos;
    uint32_t tx_sensor_id;
    uint32_t rx_sensor_id;
    float power;
};

// Port for the optional legacy standalone window. Qt and worker hosts
// publish scene snapshots and never instantiate a simulation-side viewer.
class SimulationViewport {
public:
    virtual ~SimulationViewport()=default;
    virtual bool init(int width,int height)=0;
    virtual void bindScene(SceneBuilder& scene)=0;
    virtual void setCrossInductionPaths(const std::vector<CrossInductionPath>& paths)=0;
    virtual void updateAtmosphereOverlay(const AtmosphereModel& atmosphere)=0;
    virtual void updateSensorImage(uint32_t channel,uint32_t width,uint32_t height,
                                   const std::vector<float>& image)=0;
    virtual bool frame()=0;
    virtual void close()=0;
    virtual rockyenv::sensor::SensorDevicePtr sensorDevice() const=0;
};
}
