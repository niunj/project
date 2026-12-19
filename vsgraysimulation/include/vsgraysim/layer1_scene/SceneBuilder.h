#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "vsgraysim/layer0_phys/PhysParamManager.h"
#include "vsgraysim/layer0_phys/PhysicsEngine.h"
#include "vsgraysim/layer1_scene/MultiSpectralGeometryNode.h"
#include "vsgraysim/layer1_scene/DynamicMultiSpectralNode.h"

namespace vsgraysim {

struct SensorAperture {
    uint32_t    sensor_id;
    glm::dvec3  position;        ///< World-space position (m)
    glm::dvec3  direction;       ///< Boresight direction (unit)
    double      half_angle;     ///< Receive FoV half-angle (rad)
    double      aperture_area;   ///< Aperture area (m^2)
};

class SceneBuilder {
public:
    SceneBuilder(PhysParamManagerPtr phys,
                 PhysicsEnginePtr physics = {},
                 std::vector<std::filesystem::path> searchPaths = {});

    /// Load all object configs already present in the PhysParamManager,
    /// register their physical geometry and publish spectral bindings.
    void build();

    /// Register a sensor receiver aperture (added to scene for RT intersection).
    void addSensorAperture(const SensorAperture& a);

    /// Accessor for the built MS nodes (empty until `build()` is called).
    const std::vector<std::shared_ptr<MultiSpectralGeometryNode>>& msNodes() const { return ms_nodes_; }
    const std::vector<std::shared_ptr<DynamicMultiSpectralNode>>&   dynNodes() const { return dyn_nodes_; }
    const std::vector<SensorAperture>&                            apertures() const { return apertures_; }
    /// Mutable aperture access (physics/sensor-platform sync updates
    /// positions in place each frame).
    std::vector<SensorAperture>&                                 apertures() { return apertures_; }
    void updatePhysicsTransforms();
    /// Asset poses stay live for observers without retaining the builder.
    struct Asset {
        std::string object,path;
        double scale=1.;
        std::shared_ptr<glm::dmat4> pose=std::make_shared<glm::dmat4>(1.);
        bool followsBody=false;
    };
    const std::vector<Asset>& assets() const {return assets_;}
private:
    PhysParamManagerPtr                                        phys_;
    PhysicsEnginePtr                                           physics_;
    std::vector<std::filesystem::path> paths_;
    std::vector<Asset> assets_;
    bool built_=false;
    std::vector<std::shared_ptr<MultiSpectralGeometryNode>>       ms_nodes_;
    std::vector<std::shared_ptr<DynamicMultiSpectralNode>>        dyn_nodes_;
    std::vector<SensorAperture>                                apertures_;
};

using SceneBuilderPtr = std::shared_ptr<SceneBuilder>;

} // namespace vsgraysim
