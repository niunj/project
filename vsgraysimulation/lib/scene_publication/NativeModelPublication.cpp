#include <vsgraysim/earth/NativeModelPublication.h>
#include "../voxel_assets/NativeAssetPages.h"
#include "../../src/earth/ImportedVoxelMesh.h"
#include "../../src/earth/NativeModelBake.h"

namespace vsgraysim::earth {
render::NativeVoxelScene publishNativeModel(const std::filesystem::path& source,std::string_view upAxis) {
    const auto path=voxelMeshSourcePath(source.string());
    if(!detail::legacyMesh(path))return publishStreamedModel(path,upAxis);
    VoxelModelConfig config;
    config.upAxis=upAxis;
    return publishAssetPages([&](const assets::CornerSink& emit){
        detail::streamLegacyMesh(path,detail::voxelImportTransform(config),emit);
    });
}
}
