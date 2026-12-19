#include <vsgraysim/voxel/Changes.h>
#include <vsgraysim/scene_graph/VoxelSceneGraph.h>
#include <algorithm>
#include <utility>

namespace vsgraysim::scene_graph {

SceneChanges VoxelSceneGraph::compare(const SceneState& next) const
{
    SceneChanges result;
    // Preserve the current executor's publication contract, including
    // context/material changes that may not alter an object's geometry.
    result.rebuildDraws = state_.contentRevision != next.contentRevision ||
                          state_.anchor != next.anchor;
    // Preserve the existing add/update-before-remove notification order.
    std::vector<ObjectChange> removals;
    voxel::visitObjectChanges(state_.objects,next.objects,
        [](const SceneObject& old,const SceneObject& object) {
            return voxel::ChangeFlags{
                old.geometry!=object.geometry || old.occupancy!=object.occupancy || old.terrain!=object.terrain,
                old.tint!=object.tint,old.pose!=object.pose || old.moves!=object.moves};
        },
        [&](const std::string& id,voxel::ChangeKind kind,voxel::ChangeFlags flags) {
            const bool removed=kind==voxel::ChangeKind::Removed,added=kind==voxel::ChangeKind::Added;
            result.rebuildDraws |= added||removed||flags.geometry||flags.material;
            (removed?removals:result.objects).push_back({id,added,removed,flags.geometry,flags.material,flags.pose});
        });
    for(auto& change:removals)result.objects.push_back(std::move(change));
    return result;
}

void VoxelSceneGraph::publish(SceneState state)
{
    state_ = std::move(state);
}

void VoxelSceneGraph::replaceDrawResources(const std::string& id,std::shared_ptr<const DrawResources> resources)
{
    if(!resources) {
        drawResources_.erase(id);
        drawVersions_.erase(id);
        return;
    }
    auto [version,inserted]=drawVersions_.try_emplace(id);
    const auto previous=drawResources_.find(id);
    if(inserted)version->second={nextDrawId_++,1};
    else if(previous==drawResources_.end()||previous->second!=resources)++version->second.version;
    drawResources_.insert_or_assign(id,std::move(resources));
}

void VoxelSceneGraph::publishDrawResources(DrawResourceTable resources)
{
    std::erase_if(drawVersions_,[&](const auto& item){return !resources.contains(item.first);});
    std::erase_if(drawResources_,[&](const auto& item){return !resources.contains(item.first);});
    for(auto& [id,asset]:resources)replaceDrawResources(id,std::move(asset));
}

std::optional<DrawResourceVersion> VoxelSceneGraph::drawResourceVersion(std::string_view id) const
{
    const auto found=drawVersions_.find(id);
    if(found==drawVersions_.end())return {};
    return found->second;
}

void VoxelSceneGraph::resetPublication()
{
    state_={};
    drawResources_.clear();
    drawVersions_.clear();
}

std::vector<TerrainChunk> VoxelSceneGraph::affectedChunks(const TerrainGrid& grid,
                                                          const std::vector<TerrainRegion>& regions)
{
    std::vector<TerrainChunk> result;
    const auto nx = std::min(8, grid.cellsX), nz = std::min(8, grid.cellsZ);
    for (int z = 0; z < nz; ++z) for (int x = 0; x < nx; ++x) {
        const double x0 = grid.x + (x * grid.cellsX / nx) * grid.cellSize;
        const double x1 = grid.x + ((x + 1) * grid.cellsX / nx) * grid.cellSize;
        const double z0 = grid.z + (z * grid.cellsZ / nz) * grid.cellSize;
        const double z1 = grid.z + ((z + 1) * grid.cellsZ / nz) * grid.cellSize;
        if (std::any_of(regions.begin(), regions.end(), [&](const TerrainRegion& r) {
                return r.minX <= x1 && r.maxX >= x0 && r.minZ <= z1 && r.maxZ >= z0;
            })) result.push_back({x, z});
    }
    return result;
}

}
