#include "VoxelTerrainPhysics.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace vsgraysim::earth {

VoxelTerrainPhysics::VoxelTerrainPhysics(std::shared_ptr<const VoxelTerrain> source)
    : source_(std::move(source)),volume_(source_?voxel::Volume(source_->grid(),source_->cells()):
        throw std::invalid_argument("VoxelTerrainPhysics requires a source terrain")) {
    columns_x_ = source_->columns_x_;
    columns_z_ = source_->columns_z_;
    layers_ = source_->layers_;
    cell_size_ = source_->resolution_m;
    base_y_ = source_->base_y_;
    min_x_ = source_->min_x; max_x_ = source_->max_x;
    min_z_ = source_->min_z; max_z_ = source_->max_z;
    revision_=source_->revision;
}

std::optional<bool> VoxelTerrainPhysics::occupiedLocal(double x,double y,double z) const {
    const auto cell=volume_.grid().locate({x,y,z});
    if(!cell)return {};
    return volume_.occupied((*cell)[0],(*cell)[1],(*cell)[2]);
}

bool VoxelTerrainPhysics::intersectLocal(const glm::dvec3& origin, const glm::dvec3& direction,
                                         double max_distance, glm::dvec3& hit, glm::dvec3& normal) const {
    if (!std::isfinite(glm::length(origin)) || !std::isfinite(max_distance) || !std::isfinite(glm::length(direction)) || glm::length(direction) < 1e-12 || max_distance < 0) return false;
    if(source_->appearance()&&source_->appearance()->reconstructed())return source_->EarthSurfaceSnapshot::intersectLocal(origin,direction,max_distance,hit,normal);
    const auto result=volume_.raycast(origin,direction,max_distance);
    if(!result)return false;
    hit=result->point;normal=result->normal;
    return true;
}

bool VoxelTerrainPhysics::sweepSphere(const glm::dvec3& origin, const glm::dvec3& direction,
                                      double radius, double max_distance,
                                      glm::dvec3& hit, glm::dvec3& normal) const {
    if(radius==0)return intersectLocal(origin,direction,max_distance,hit,normal);
    const auto result=volume_.sweep(origin,direction,radius,max_distance);
    if(!result)return false;
    hit=result->point;normal=result->normal;
    return true;
}

std::size_t VoxelTerrainPhysics::damage(const DamageEvent& event) {
    if (!std::isfinite(glm::length(event.point)) || !std::isfinite(event.energy)||
        !std::isfinite(event.radius)||event.radius<0||(event.energy<=0&&event.radius==0)) return 0;
    // Crater radius from energy (simple blast scaling: r ∝ E^(1/3)).
    const double radius = event.radius > 0 ? event.radius
        : std::max(cell_size_ * 1.5, std::cbrt(std::max(event.energy, 1.0)) * .12);
    if (radius <= 0) return 0;
    const auto removed=volume_.removeSphere(event.point,radius);
    destroyed_+=removed;
    if (removed) ++revision_;
    return removed;
}

std::size_t VoxelTerrainPhysics::collapse() {
    const auto moved=volume_.settle();
    if(moved)++revision_;
    return moved;
}

std::size_t VoxelTerrainPhysics::voxelCount() const {return volume_.cells().count();}

std::vector<VoxelTerrainPhysics::Cluster> VoxelTerrainPhysics::extractClusters(size_t minimumVoxels) const {
    return volume_.clusters(minimumVoxels);
}

std::shared_ptr<VoxelTerrain> VoxelTerrainPhysics::commit() const {
    // Reuse immutable input pages, never copy a derived mesh only to clear it.
    // A fresh surface also gives sibling edits independent ray cache identities.
    auto result=std::make_shared<VoxelTerrain>();
    const auto& src=*source_;
    result->anchor=src.anchor;
    result->source=src.source;
    result->orbital=src.orbital;
    result->declaration=src.declaration;
    result->material_config=src.material_config;
    result->provenance_assumed=src.provenance_assumed;
    result->strict=src.strict;
    result->dem_spacing_m=src.dem_spacing_m;
    result->imagery_spacing_m=src.imagery_spacing_m;
    result->resident_tiles=src.resident_tiles;
    result->reused_tiles=src.reused_tiles;
    result->has_map_layers=src.has_map_layers;
    result->grid_size=src.grid_size;
    result->appearance_=src.appearance();
    if(!result->appearance_) {
        result->imagery_width=src.imagery_width;
        result->imagery_height=src.imagery_height;
        result->imagery_rgba=src.imagery_rgba;
        result->normal_rgba=src.normal_rgba;
        result->mr_rgba=src.mr_rgba;
    }
    result->min_x=min_x_;result->max_x=max_x_;
    result->min_z=min_z_;result->max_z=max_z_;
    result->base_y_=base_y_;
    result->resolution_m=cell_size_;
    result->columns_x_=columns_x_;result->columns_z_=columns_z_;result->layers_=layers_;
    result->occupied_=volume_.cells();
    result->revision=revision_;
    result->rebuildMesh();
    return result;
}
} // namespace vsgraysim::earth
