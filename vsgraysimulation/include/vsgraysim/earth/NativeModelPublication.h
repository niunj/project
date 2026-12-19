#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>
#include <filesystem>
#include <string_view>

namespace vsgraysim::earth {

// Original authored surface for the model workbench. With an explicitly
// associated .native.vxdraw the viewport reads native pages without decoding
// the legacy scene graph in the preview process.
render::NativeVoxelScene publishNativeModel(const std::filesystem::path& source,std::string_view upAxis);

}
