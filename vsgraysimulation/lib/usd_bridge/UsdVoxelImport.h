#pragma once
#include "../voxel_assets/AssetStream.h"
namespace vsgraysim::earth {
void streamUsdVoxelMesh(const std::string&,const glm::dmat4&,const assets::CornerSink&);
}
