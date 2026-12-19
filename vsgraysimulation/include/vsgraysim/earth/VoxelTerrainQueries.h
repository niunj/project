#pragma once
#include <array>
#include <functional>
#include <optional>
#include <vector>

namespace vsgraysim::earth {
struct VoxelSceneSnapshot;
struct VoxelSceneObject;

struct VoxelChangeRegion {
    std::array<double,3> min,max;
};
using VoxelChangeVisitor=std::function<void(const VoxelChangeRegion&)>;
/// Terrain edits including the stitch halo. A false result requires full replacement.
bool visitVoxelEarthDisplayChanges(const VoxelSceneObject&,const VoxelSceneObject&,const VoxelChangeVisitor&);

struct TerrainHeightProbe {
    double east,south;
    std::optional<double> height;
};
/// Highest terrain hit per local ENU sample. A missing hit remains empty.
/// Returns false only if the scene contains no terrain objects.
bool sampleVoxelTerrainHeights(const VoxelSceneSnapshot&,std::vector<TerrainHeightProbe>&);
}
