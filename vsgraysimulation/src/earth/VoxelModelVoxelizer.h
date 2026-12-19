#pragma once
#include "NativeModelBake.h"
#include <memory>
#include <string>

namespace vsgraysim::earth {

class VoxelTerrain;

struct VoxelModel {
    std::shared_ptr<VoxelTerrain> terrain;  ///< render snapshot
    glm::dvec3 origin{0,0,0};               ///< world offset of voxel (0,0,0)
    double cellSize = 1.0;
    int nx = 0, ny = 0, nz = 0;
    std::size_t occupiedCount = 0;
};

VoxelModel publishVoxelBake(NativeModelBake bake);

/// Load any supported mesh format and voxelise it.
/// Supported: .obj (native), .glb/.gltf/.fbx/.dae/.ply/.stl/.3ds (Assimp),
/// .usd/.usda/.usdc (polygon meshes and PreviewSurface), .vsg/.vsgt/.vsgb.
/// .osg/.osgt/.osgb/.ive require a converted sidecar. A legacy VSG asset
/// can also opt into a converted .native.glb/.native.gltf/.native.obj sidecar.
/// USD stage units and up axis are applied before the optional model configuration transform.
VoxelModel voxelizeFile(const std::string& path, const VoxelModelConfig& config = {});

}
