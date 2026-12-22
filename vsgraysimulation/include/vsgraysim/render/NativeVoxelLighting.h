#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>

#include <array>
#include <cstdint>
#include <memory>
#include <span>

namespace vsgraysim::render {

// Six linear, signed-axis lobes in +X, -X, +Y, -Y, +Z, -Z order.
// Diffuse contains bounce radiance and sky visibility. Reflection contains
// premultiplied local radiance and the fraction of sky it replaces.
struct alignas(16) NativeDrawLighting {
    using Lobe=std::array<float,4>;
    std::array<Lobe,6> diffuse{{
        {0,0,0,1},{0,0,0,1},{0,0,0,1},
        {0,0,0,1},{0,0,0,1},{0,0,0,1}
    }};
    std::array<Lobe,6> reflection{};
    // Per axis: diffuse sun, diffuse sky, mirror sun, mirror sky.
    // RGB10 sqrt-encoded transfer, independent of lamp and emissive radiance.
    std::array<std::array<uint32_t,4>,6> transport{};
};
static_assert(sizeof(NativeDrawLighting)==18*4*sizeof(float));

struct NativeVoxelLightingStats {
    uint32_t builtGeometry=0, residentGeometry=0, rebuiltInstanceTree=0, refittedInstanceTree=0;
    // Geometry that is intentionally left to the GPU screen-space lighting
    // path because constructing a CPU triangle BVH would exceed the per-frame
    // lighting budget.  This is a streaming fallback, not a physics change.
    uint32_t pendingGeometry=0; // CPU lighting only, GPU draw remains available
    uint32_t deferredGeometry=0, deferredTriangles=0;
    uint32_t sharedProbes=0,terrainProbesReused=0;
    uint32_t invalidatedProbes=0, refreshedProbes=0, residentProbes=0, pendingProbes=0;
};

class NativeVoxelLighting {
public:
    NativeVoxelLighting();
    ~NativeVoxelLighting();
    NativeVoxelLighting(const NativeVoxelLighting&) = delete;
    NativeVoxelLighting& operator=(const NativeVoxelLighting&) = delete;

    // The caller supplies the same validated snapshot used for GPU drawing.
    // Output holds one entry per scene.draws in the same order until update.
    void update(const NativeVoxelScene&,const NativeVoxelView&);
    // Only the hybrid renderer resolves facade microgeometry in screen space.
    void update(const NativeVoxelScene&,const NativeVoxelView&,bool screenRelief);
    std::span<const NativeDrawLighting> draws() const;
    const NativeVoxelLightingStats& stats() const;
    void reset();

    // Serialize with update. Slots have independent aging and invalidation.
    void selectView(uint64_t);
    void releaseView(uint64_t);
private:
    friend class NativeVoxelRenderer;
    // Reuse the validated texture page identity produced by the streaming
    // worker, including for geometry whose BVH becomes ready on a later tick.
    void publishGeometryKey(const std::shared_ptr<const NativeGeometryPage>&,uint64_t,uint64_t,
                            const NativeVec3& low,const NativeVec3& high);
    void publishTextureKey(const std::shared_ptr<const NativeTexturePage>&,uint64_t,uint64_t);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
