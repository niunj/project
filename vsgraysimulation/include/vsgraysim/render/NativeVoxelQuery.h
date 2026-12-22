#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>

#include <span>
#include <string_view>

namespace vsgraysim::render {

struct NativeVoxelQueryRay {
    NativeVec3 origin{},direction{0.f,0.f,-1.f};
    float nearDistance=0.f,farDistance=1.e30f;
};

struct NativeVoxelQuerySection {
    std::string_view object;
    NativeVec3 normal{0.f,1.f,0.f};
    float distance=0.f; // Retain dot(object-local point, normal) >= distance.
    bool occupancy=false; // Match NativeVoxelSection on the displayed grid.
};

struct NativeVoxelQueryHit {
    size_t instance=0;
    std::array<uint32_t,3> coordinate{};
    NativeSolidCell cell{};
    float distance=0.f;
    bool cap=false;
};

// Local axis-aligned contiguous occupancy through a picked cell, in grid
// metres. Voids terminate a run. This is not sub-voxel wall thickness.
std::optional<NativeVec3> nativeOccupiedSpan(const NativeSolidInstance&,
    std::array<uint32_t,3> coordinate);

// Display-side picking uses the published render contours and surface layers.
// Norm of direction must be one for returned distances to be in metres.
// The instance transform preserves the supplied world-space ray parameter.
std::optional<NativeVoxelQueryHit> nativeQuerySolid(
    const NativeVoxelScene&,const NativeVoxelQueryRay&,
    std::optional<NativeVoxelQuerySection> section=std::nullopt,
    std::span<const std::string> surfaceFallbacks={});

}
