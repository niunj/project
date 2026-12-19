#include "VoxelModelVoxelizer.h"
#include "ImportedVoxelMesh.h"
#include "VoxelTerrain.h"

namespace vsgraysim::earth {
VoxelModel publishVoxelBake(NativeModelBake bake) {
    const auto& p=bake.origin;
    auto terrain=VoxelTerrain::fromOccupancy({p.x,p.y,p.z},bake.cellSize,bake.nx,bake.ny,bake.nz,bake.occupied,false);
    if(bake.appearance)terrain->setAppearance(std::move(bake.appearance));
    return {std::move(terrain),p,bake.cellSize,bake.nx,bake.ny,bake.nz,bake.occupiedCount};
}

VoxelModel voxelizeFile(const std::string& path,const VoxelModelConfig& config) {
    const auto source=voxelMeshSourcePath(path);
    if(!detail::legacyMesh(source))return publishVoxelBake(bakeNativeFile(source,config));
    if(config.displayGlass)throw std::invalid_argument("display glass mask requires a source-clipped OBJ file");
    detail::ImportedVoxelMesh mesh;
    detail::streamLegacyMesh(source,detail::voxelImportTransform(config),
        [&](const auto& p,const auto& material){mesh.add(p,material);});
    return publishVoxelBake(detail::bakeMesh(mesh,config));
}
}
