#pragma once
#include <vsgraysim/earth/NativeEarthViewSession.h>
namespace vsgraysim::earth {
// Pixel-centred ray for both exact voxel traversal and displayed surface pages.
std::optional<render::NativeVoxelQueryRay> nativeEarthPickRay(
    const NativeEarthViewFrame&,const NativeEarthCamera&,double x,double y);
}
