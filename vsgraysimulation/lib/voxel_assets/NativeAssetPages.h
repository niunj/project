#pragma once
#include "AssetStream.h"
#include <vsgraysim/render/NativeVoxelScene.h>
#include <string_view>

namespace vsgraysim::earth {
render::NativeVoxelScene publishAssetPages(const std::function<void(const assets::CornerSink&)>&);
struct VoxelModelConfig;
// Standalone solid archive with no triangle fallback.
render::NativeVoxelScene publishSolidModel(const std::filesystem::path&,const VoxelModelConfig&);
render::NativeVoxelScene publishStreamedModel(const std::filesystem::path&,std::string_view upAxis);
}
