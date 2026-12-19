#pragma once
#include <rocky_env/DynamicScene.h>
#include <rocky_env/SensorDevice.h>
#include <map>
#include <utility>

namespace vsgraysim::render { class VulkanRayScene; }

namespace rockyenv::sensor {
// One immutable topology generation. A pose change updates the TLAS or the
// packed instance matrices, without rebuilding the per-object acceleration.
class SensorAcceleration {
public:
    // Temporary upload streams for the compute traversal fallback. Retain
    // only instances after upload. Hardware traversal uses the TLAS directly.
    struct Streams {
        std::vector<GpuBvhNode> nodes;
        std::vector<uint32_t> primitives;
        std::vector<GpuSceneInstance> instances;
    };
    SensorAcceleration(SensorDevicePtr, const std::vector<SceneInstance>&,
                       Streams&, SceneResourceStats&, const SensorAcceleration* previous=nullptr);
    void setTransforms(const std::vector<glm::dmat4>&,const std::vector<bool>&,
                       std::vector<GpuSceneInstance>&);
    std::shared_ptr<vsgraysim::render::VulkanRayScene> rayScene() const { return tlas; }
private:
    struct MeshAcceleration;
    using MeshKey=std::pair<std::string,uint32_t>;
    SensorDevicePtr owner_;
    std::map<MeshKey,std::shared_ptr<const MeshAcceleration>> meshAccelerations_;
    std::vector<std::pair<size_t,size_t>> computeInstanceSpans_;
    size_t instanceCount=0;
    std::shared_ptr<vsgraysim::render::VulkanRayScene> tlas;
};
}
