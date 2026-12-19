#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>
#include <vulkan/vulkan.h>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace vsgraysim::render {

class VulkanComputeDispatch;

// One cluster draw and its resident alternatives, in a single local chart.
// Tier zero is finest. Indices and base vertices refer to the binding that
// will be recorded for that tier. A zero count means no bound resident tier.
struct alignas(16) NativeGpuCluster {
    static constexpr uint32_t tierCount=3;
    NativeMatrix localToWorld{};
    std::array<float,4> low{},high{},sphere{},geometricErrorM{};
    // In counted mode the fourth words are indexed by sorted destination,
    // independently of source order. indexCount.w is zero or a head length,
    // with bit 31 set for continuations. firstIndex.w is the source ID.
    std::array<uint32_t,4> indexCount{},firstIndex{};
    std::array<int32_t,4> vertexOffset{};
    // x firstInstance, y spatial leaf, z available tier bits.
    // w 0 = per-tier offsets, 1 = shared slab, >=2 = packed offset + 2.
    std::array<uint32_t,4> instance{};
};
static_assert(sizeof(NativeGpuCluster)==192);
static_assert(sizeof(VkDrawIndexedIndirectCommand)==20);

// Both the CPU scheduler and the compute shader estimate projected error
// using the Jacobian of homogeneous division and the enclosing sphere.
// Eye-plane crossings return infinity and request the finest quality tier.
float nativeClusterPixelsPerMetre(const NativeMatrix&,const std::array<float,4>& sphere,VkExtent2D);

class NativeGpuClusters {
public:
    NativeGpuClusters(VkDevice,VkPhysicalDevice);
    ~NativeGpuClusters();
    NativeGpuClusters(const NativeGpuClusters&)=delete;
    NativeGpuClusters& operator=(const NativeGpuClusters&)=delete;

    // Pass this during device creation, or merge drawIndirectFirstInstance
    // into the application's VkPhysicalDeviceFeatures2 chain.
    static VkPhysicalDeviceFeatures2 deviceFeatures(VkPhysicalDevice);
    static bool supports(VkPhysicalDevice);
    static constexpr VkDeviceSize inputBytes(uint32_t clusters) {
        return VkDeviceSize(clusters)*sizeof(NativeGpuCluster);
    }
    static constexpr VkDeviceSize commandBytes(uint32_t clusters) {
        return VkDeviceSize(clusters)*NativeGpuCluster::tierCount*sizeof(VkDrawIndexedIndirectCommand);
    }
    static constexpr VkDeviceSize commandOffset(uint32_t cluster,uint32_t tier) {
        return (VkDeviceSize(cluster)*NativeGpuCluster::tierCount+tier)*sizeof(VkDrawIndexedIndirectCommand);
    }

    // Update only once the preceding frame's descriptor set is retired. The
    // caller declares host-write -> compute-read and compute-write ->
    // indirect-read in its frame graph. Counted draws consume only the live prefix.
    void bindFrame(VkBuffer inputs,VkBuffer commands,VkDescriptorBufferInfo visibility,uint32_t clusters,VkExtent2D viewport,float pixelError,const NativeMatrix& clip,bool counted=false);
    void record(VkCommandBuffer) const;

private:
    struct alignas(16) Push {
        std::array<float,4> viewport{};
        std::array<uint32_t,4> counts{};
        NativeMatrix clip{};
    };
    static_assert(sizeof(Push)==96);
    std::unique_ptr<VulkanComputeDispatch> compute_;
    uint32_t maxGroups_=0,storageRange_=0;
    Push parameters_{};
};

struct NativeClusterPageCost {
    uint64_t residentBytes=0,uploadBytes=0;
    bool resident=false;
};

struct NativeClusterPageDemand {
    static constexpr uint32_t missingPage=UINT32_MAX;
    std::array<uint32_t,NativeGpuCluster::tierCount> pages{missingPage,missingPage,missingPage};
    std::array<float,NativeGpuCluster::tierCount> projectedErrorPixels{};
    float targetErrorPixels=1.f;
    float priority=0.f;
    uint8_t gpuTier=UINT8_MAX;
};

// Incremental headroom after accounting for all existing resident allocations
// and uploads already reserved by other passes or resource classes.
struct NativeClusterBudget {uint64_t residentBytes=0,uploadBytes=0;};

struct NativeClusterStreamingPlan {
    std::vector<uint32_t> uploads;
    // One bit per page tier. Includes already resident and newly reserved pages.
    std::vector<uint8_t> admittedTiers;
    uint64_t residentBytes=0,uploadBytes=0;
    uint32_t pendingPromotions=0;
    bool mandatoryOverflow=false;
};

// Every demand receives a drawable tier. Overflow of mandatory coverage is
// explicit, and optional quality upgrades never exceed either budget.
NativeClusterStreamingPlan planNativeClusterStreaming(std::span<const NativeClusterPageDemand>,
    std::span<const NativeClusterPageCost>,NativeClusterBudget);

}
