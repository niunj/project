#pragma once
#include <vsgraysim/earth/NativeVoxelPublication.h>

namespace vsgraysim::earth::detail {

// Build immutable GPU-readable pages without changing the authoritative volume.
render::NativeSolidInstance publishSolid(const VoxelSceneObject&,const render::NativeMatrix&,
    const VoxelSceneObject* previousObject,const render::NativeSolidInstance* previousInstance,
    NativeVoxelPublicationStats&,bool allowSubdivision);

}
