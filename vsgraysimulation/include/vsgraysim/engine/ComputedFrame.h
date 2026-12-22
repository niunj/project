#pragma once
#include <cstdint>
#include <array>
namespace vsgraysim::sdk {
enum class ProductUse : std::uint8_t { Unused, Generated, Reused };
struct ComputedFrame {
    ProductUse sky=ProductUse::Unused,spectrum=ProductUse::Unused;
    // Device-wide cache snapshot at submission, excluding private fallbacks.
    std::uint64_t residentBytes=0,budgetBytes=0;
    ProductUse optics=ProductUse::Unused,cloudShadow=ProductUse::Unused;
    ProductUse cloudDensity=ProductUse::Unused,cloudOptics=ProductUse::Unused;
    std::uint32_t opticalUploadBytes=0,sharedSolidProbes=0,virtualShadowPagesReused=0,sharedShadowPages=0;
    std::uint32_t importedImages=0,exportedImages=0,importedImageBytes=0,terrainProbesReused=0;
    std::uint32_t computeClients=1,discoveryFallbacks=0,discoveryWaitUs=0;
    std::uint64_t globalComputeBudgetBytes=0,autoExportsTotal=0;
    std::uint32_t mergedDecodes=0,predictedPages=0,predictedHits=0,predictedGpuHints=0;
};
// Separate query keeps the layout of the by-value P6 ComputedFrame stable.
struct ResidencyFrame {
    // Physical ledger and logical cache subsets overlap. Never sum the two.
    std::uint64_t globalResidentBytes=0,globalResidencyLimit=0;
    std::uint64_t terrainCacheBytes=0,geometryCacheBytes=0,textureCacheBytes=0,lightingCacheBytes=0;
    std::uint32_t residencyMembers=1,asyncRequests=0,readyOnArrival=0,directImages=0,avoidedCopyBytes=0;
    bool residencyPressure=false;
};
// Keep separate from P8's by-value return type. Allocation sizes describe
// the adopted backing store, not the amount of PCIe traffic avoided.
struct DynamicPageFrame {
    std::uint64_t adoptedSolidBytes=0,adoptedChartBytes=0,adoptedSpatialBytes=0;
    std::uint64_t solidCowBytes=0,chartCowBytes=0,solidUploadBytes=0,chartUploadBytes=0;
    std::uint32_t solidBankDetaches=0,adoptedProbeBlocks=0,sharedSolidProbes=0;
    std::uint32_t terrainDevicePages=0,terrainDeviceMisses=0,terrainDeviceEvicted=0;
};
// Independent allows larger GPU-local read replicas if there is headroom.
// All modes fall back to direct sharing when the device is under pressure.
enum class ResourcePriority : std::uint8_t { Preview, Normal, Foreground, Independent };
struct ResourcePlanFrame {
    std::uint64_t privateBrickBytes=0,readReplicaBytes=0,readReplicaBudget=0;
    std::uint32_t modelDevicePages=0,modelDeviceMisses=0,readReplicaWaits=0;
    std::uint32_t weatherCacheVersions=0,probeCacheVersions=0;
};
// Counters belong to the displayed serial. Ranges are zero when the
// associated pass is absent. Tier describes whole-frame headroom.
// Query ShadingFrame for per-pass decisions. A zero budget preserves the reference path.
struct AdaptiveQualityFrame {
    double gpuMs=0;
    float budgetMs=0,solarDiskRangeM=0;
    std::uint32_t brickPartitions=0;
    std::uint8_t tier=0;
    bool expandedEdgeSampling=false,cloudFullRate=false;
};
// Order is stable across APIs. Coverage is conservative tile/bin coverage,
// budgets reflect the last completed feedback, and costs belong to this frame.
struct ShadingFrame {
    enum Channel : unsigned { Ground,Solid,Lighting,Clouds,Ocean,Count };
    std::array<std::uint8_t,Count> tier{};
    std::array<float,Count> gpuMs{},coverage{},budgetMs{};
    bool solarCacheHit=false;
    std::uint32_t retainedProbeBytes=0;
};
struct SharedPageFrame {
    std::uint64_t pageUploadBytesSaved=0,publisherCopyBytesSaved=0;
    std::uint32_t importedGeometryPages=0,importedTexturePages=0,importedTerrainPages=0;
    std::uint32_t sharedPageCount=0,pageTimelineWaits=0,assetWaitUs=0,localPageHits=0;
};
}
