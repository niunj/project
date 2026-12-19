#pragma once
#include <nlohmann/json.hpp>
#include <vsgraysim/earth/VoxelSpatialMath.h>
#include <array>
#include <vsgraysim/voxel/Pages.h>
#include <vector>
#include <string>
#include <memory>
namespace vsgraysim::earth {
class VoxelTerrain;
nlohmann::json normalizeVoxelMaterial(const nlohmann::json&);
// Original immutable cell chart; cropped damage fragments retain the same map.
class VoxelSensorMaterials {
public:
    static std::shared_ptr<const VoxelSensorMaterials> load(const nlohmann::json&,const VoxelTerrain&,const nlohmann::json& base,bool checkpoint=false);
    nlohmann::json encode()const;
    std::shared_ptr<const VoxelSensorMaterials> paint(const VoxelTerrain&,const nlohmann::json& patches,
        const nlohmann::json& radarFallback={})const;
    std::shared_ptr<const VoxelSensorMaterials> settled(const VoxelTerrain&)const;
    std::shared_ptr<const VoxelSensorMaterials> remapped(const VoxelTerrain& source,const VoxelTerrain& target,
                                                        const std::vector<uint32_t>& destinations)const;
    const nlohmann::json& at(const glm::dvec3& local)const;
    const std::vector<nlohmann::json>& palette()const{return palette_;}
    uint16_t index(const glm::dvec3& local)const;
private:
    glm::dvec3 origin_;double cell_=1;std::array<int,3> dimensions_{};
    voxel::MaterialPartition cells_;std::vector<nlohmann::json> palette_;
};
}
