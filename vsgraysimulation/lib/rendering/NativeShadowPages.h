#pragma once

#include "NativeDirectionalShadow.h"

#include <vulkan/vulkan.h>
#include <memory>
#include <span>

namespace vsgraysim::render {

struct NativeShadowReceiver {
    NativeVec3 low,high;
    NativeMatrix pose;
};

struct NativeShadowCaster {
    NativeShadowReceiver bounds;
    // The rendered geometry page and base-color alpha page (two words each).
    // The alpha words may be zero for an opaque material.
    std::array<uint64_t,4> content;
    float alphaCutoff=0.f,alphaMultiplier=1.f;
    uint32_t commandIndex=0;
};

struct NativeShadowPageDraw {
    uint32_t cascade;
    VkRect2D rect;
    NativeMatrix clip;
    std::vector<uint32_t> casters;
    struct VoxelDraw {uint32_t instance;VkRect2D scissor;};
    std::vector<VoxelDraw> voxelCasters;
};

struct NativeShadowPageState;
struct NativeShadowPlan;

// This cache belongs to one renderer and its atlas. prepare() calculates the
// next mapping without modifying the last completed mapping. The renderer
// records page draws and commits that plan only after its GPU fence completes.
class NativeShadowPages {
public:
    static constexpr uint32_t voxelTag=1u<<31;
    static constexpr uint32_t grid=12,pagePixels=128,gutter=2,atlasAxis=20;
    static constexpr uint32_t stride=pagePixels+2*gutter,atlasExtent=atlasAxis*stride;
    static constexpr uint32_t capacity=atlasAxis*atlasAxis;
    static constexpr uint32_t tableEntries=NativeDirectionalShadow::cascadeCount*grid*grid;

    NativeShadowPlan prepare(const NativeDirectionalShadow&,const NativeMatrix& cameraClip,
        std::span<const NativeShadowReceiver>,const std::array<std::span<const NativeShadowCaster>,4>&) const;
    void commit(const NativeShadowPlan&);
    void reset();

private:
    std::shared_ptr<const NativeShadowPageState> completed_;
};

struct NativeShadowPlan {
    // Cascade-major, then row-major. 0 = missing, UINT32_MAX = proven lit,
    // other entries = physical atlas slot plus one.
    std::array<uint32_t,NativeShadowPages::tableEntries> pageTable{};
    std::vector<NativeShadowPageDraw> dirtyPages;
    uint32_t requestedPages=0,reusedPages=0,missingPages=0,litPages=0,evictedPages=0;

private:
    friend class NativeShadowPages;
    std::shared_ptr<const NativeShadowPageState> previous_,next_;
};

}
