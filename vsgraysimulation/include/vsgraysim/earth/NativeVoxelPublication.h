#pragma once

#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/render/NativeEarth.h>
#include <vsgraysim/render/NativeVoxelScene.h>
#include <cstddef>
#include <span>
#include <string_view>

namespace vsgraysim::earth {

render::NativeEarthSettings nativeEarthSurroundingTerrain(const VoxelSceneSnapshot&,
    std::span<const render::NativeEarthSettings::ChartSurface> retained={});
render::NativeSceneWeather nativeSceneWeather(const VoxelSceneSnapshot&,double sceneSeconds);
std::size_t appendNativeTerrainLods(render::NativeVoxelScene&);

struct NativeVoxelPublicationStats {
    std::size_t geometryPagesBuilt = 0, geometryPagesReused = 0;
    std::size_t texturePagesBuilt = 0, texturePagesReused = 0;
    std::size_t terrainBlocksRebuilt = 0, terrainBlocksReused = 0;
    std::size_t solidPagesExamined = 0, solidPagesScheduled = 0;
    std::size_t solidPagesBuilt = 0, solidPagesReused = 0;
};

// Product adapter. It consumes immutable simulation snapshots and owns only
// their derived render pages. Neither Vulkan nor the viewer participates in
// preparing a publication.
class NativeVoxelPublication {
public:
    // A voxel-only viewport requests solid pages even for untagged imported
    // models. Section selection remains independent and uses physical cells.
    enum class Solids { Authored, AllVolumes };
    explicit NativeVoxelPublication(Solids solids = Solids::Authored);
    ~NativeVoxelPublication();
    NativeVoxelPublication(const NativeVoxelPublication&)=delete;
    NativeVoxelPublication& operator=(const NativeVoxelPublication&)=delete;

    const render::NativeVoxelScene& update(VoxelSceneSnapshotPtr,std::string_view selectedSolid={});
    // Counts for the most recent accepted snapshot. Geometry includes all LODs.
    const NativeVoxelPublicationStats& stats() const;
private:
    struct State;
    std::unique_ptr<State> state_;
};

}
