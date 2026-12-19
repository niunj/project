#pragma once

#include <vsgraysim/render/NativeEarth.h>
#include <filesystem>

namespace vsgraysim::earth {

// Import adapter only. It consumes the existing voxel-geodetic catalogs and
// Rocky global-geodetic TMS layer descriptions. NativeEarth owns display.
std::unique_ptr<render::NativeEarthTileSource> openNativeEarthTileSource(const std::filesystem::path& map);

}
