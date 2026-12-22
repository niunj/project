#pragma once
#include <vsgraysim/earth/NativeVoxelPublication.h>

namespace vsgraysim::earth::detail {

// A region is optional. If a fragment loses its clipped source, omit
// the second grid and publish the complete remaining model once.
bool hasLocalDisplayRegion(const VoxelSceneObject&);

// Build immutable GPU-readable pages without changing the authoritative volume.
render::NativeSolidInstance publishSolid(const VoxelSceneObject&,const render::NativeMatrix&,
    const VoxelSceneObject* previousObject,const render::NativeSolidInstance* previousInstance,
    NativeVoxelPublicationStats&,bool allowSubdivision,bool inner=false);

}
