#pragma once
#include "VoxelSurfaceAppearance.h"
#include <optional>
#include <vector>
#include <string>

namespace vsgraysim::earth {
struct VoxelDisplayGlassConfig {
    std::string path;
    uint32_t materialId;
    float transmission;
    float roughness;
};

/// Convert a supported mesh asset into a voxel model
/// usable by VoxelTerrainPhysics. The result is a VoxelTerrain-compatible
/// occupancy grid so collision, damage and collapse share the same code
/// path as terrain.
///
/// Voxelisation: for each occupied voxel we test whether the voxel AABB
/// intersects any triangle of the source mesh. The resolution is chosen so
/// the largest dimension of the model fits the requested voxel count.
struct VoxelModelConfig {
    int maxDimension = 64;          ///< upper bound; auto fits the existing 4M-cell budget
    double voxelSize = 0;           ///< 0 = auto-derive from model bounds
    double margin = 0.02;           ///< extra padding around the model (metres)
    double unitsToMetres = 1.;
    std::string upAxis = "y"; // y-up native, z-up OSG -> (x,z,-y)
    bool fillInterior = true;      ///< flood-fill watertight shells; false keeps surface cells only
    bool sourceSurface = false;    ///< clip source triangles per occupied cell; retain thin structures
    unsigned workers = 4;          ///< bounded CPU atlas preparation; 1 is deterministic reference
    unsigned sourceAtlasTile = 10; ///< maximum texels per clipped source patch, including its border
    std::optional<VoxelDisplayGlassConfig> displayGlass; ///< optional categorical UV mask for OBJ display only
};


struct NativeModelBake {
    glm::dvec3 origin{};
    double cellSize=0;
    int nx=0,ny=0,nz=0;
    size_t occupiedCount=0;
    std::vector<bool> occupied;
    std::shared_ptr<const VoxelSurfaceAppearance> appearance;
};

namespace detail {
struct ImportedVoxelMesh;
glm::dmat4 voxelImportTransform(const VoxelModelConfig&);
NativeModelBake bakeMesh(const ImportedVoxelMesh&,const VoxelModelConfig&);
}
NativeModelBake bakeNativeFile(const std::string& path,const VoxelModelConfig& config={});
std::string modelSourceVersion(const std::string& path,std::vector<std::string>* sidecars=nullptr);
std::string voxelMeshSourcePath(const std::string& path);
}
