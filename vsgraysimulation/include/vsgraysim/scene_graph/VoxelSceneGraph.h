#pragma once

#include <array>
#include <compare>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace vsgraysim::scene_graph {

struct TerrainGrid {
    double x = 0., z = 0., cellSize = 0.;
    int cellsX = 0, cellsZ = 0;
    bool operator==(const TerrainGrid&) const = default;
};

struct TerrainRegion {
    double minX, minZ, maxX, maxZ;
};

struct TerrainChunk {
    int x, z;
    auto operator<=>(const TerrainChunk&) const = default;
};

struct SceneObject {
    // Immutable references owned by the world. They are process-local keys
    // in this adapter and do not depend on draw nodes or GPU buffers.
    std::shared_ptr<const void> geometry, occupancy;
    std::array<double, 16> pose{}; // column-major instance to scene-local matrix
    std::array<float, 4> tint{};
    std::optional<TerrainGrid> terrain;
    bool moves = false;
};

struct SceneState {
    uint64_t tick = 0, revision = 0, contentRevision = 0;
    std::array<double, 4> anchor{}; // geodetic lat, lon, ellipsoid height, heading
    std::map<std::string, SceneObject, std::less<>> objects;
};

struct ObjectChange {
    std::string id;
    bool added = false, removed = false, geometry = false, material = false, pose = false;
};

struct SceneChanges {
    std::vector<ObjectChange> objects;
    bool rebuildDraws = false;
};

// Display assets are owned separately from simulation state. Implementations
// supply immutable material bindings and drawable ranges for a publication.
class DrawResources {
public:
    virtual ~DrawResources() = default;
};
using DrawResourceTable=std::map<std::string,std::shared_ptr<const DrawResources>,std::less<>>;

struct DrawResourceVersion {
    uint64_t id=0;
    uint64_t version=0;
    auto operator<=>(const DrawResourceVersion&) const = default;
};

/// Read-only world index owned by one presentation thread.
class VoxelSceneGraph {
public:
    SceneChanges compare(const SceneState& next) const;
    void publish(SceneState state);
    const SceneState& state() const { return state_; }
    const DrawResourceTable& drawResources() const { return drawResources_; }
    void publishDrawResources(DrawResourceTable resources);
    void replaceDrawResources(const std::string& id,std::shared_ptr<const DrawResources> resources);
    std::optional<DrawResourceVersion> drawResourceVersion(std::string_view id) const;
    void resetPublication();

    // Matches the canonical terrain surface's row-major partition. Regions
    // include the halo reported by the voxel surface adapter.
    static std::vector<TerrainChunk> affectedChunks(const TerrainGrid& grid,
                                                    const std::vector<TerrainRegion>& regions);
private:
    SceneState state_;
    DrawResourceTable drawResources_;
    std::map<std::string,DrawResourceVersion,std::less<>> drawVersions_;
    uint64_t nextDrawId_=1;
};

}
