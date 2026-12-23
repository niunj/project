#pragma once
#include <vsgraysim/foundation/DeviceId.h>

#include <vsgraysim/render/NativeVoxelScene.h>
#include <vsgraysim/render/NativeVoxelPresentation.h>
#include <vulkan/vulkan.h>
#include <memory>
#include <chrono>
#include <future>
#include <functional>
#include <span>
#include <optional>

namespace vsgraysim::render {

struct NativeVoxelPassTiming {
    std::string name;
    // Time between consecutive GPU queue completion markers.
    double gpuMs=0.;
};

struct NativeVoxelCpuTiming {
    double setupMs=0., prepareMs=0., uploadsMs=0., scheduleMs=0., recordMs=0., submitMs=0.;
    double fenceWaitMs=0., historyMs=0., readbackMs=0., retireMs=0.;
    // Nested components of prepareMs.
    double pageIndexMs=0., solidDemandMs=0., geometryPlanMs=0., lightingMs=0., solidTraceMs=0., shadowPlanMs=0.;
};

// The mapped pixels are ready independently of owner-thread stats retirement.
// Holding the lease prevents the renderer reusing this buffer.
struct NativeDisplayCompletion {
    std::shared_ptr<const uint8_t> pixels;
    VkExtent2D extent{};
    uint64_t serial=0;
    std::chrono::steady_clock::time_point ready;
};

class ExternalDisplayBuffer;
struct NativeDisplaySelection;
struct NativeVoxelFrame {
    uint32_t cachedModelTiles=0; // subset of solidTileClasses[1]
    uint64_t materialFitBytes=0;
    uint32_t glassTilesSubmitted=0,visibleMaterialGroups=0;
    uint64_t receiverHistoryBytes=0;
    bool receiverHistoryEligible=false;
    uint64_t pointVisibilityBytes=0,glassVisibilityBytes=0;
    bool pointVisibilityReused=false;
    uint32_t surfaceTileCapacity=0,solidTilesSubmitted=0,oceanTilesSubmitted=0,oceanWorkgroups=0;
    std::array<uint32_t,3> solidTileClasses{}; // terrain, model, mixed
    bool surfaceQueueReused=false,opaqueOrderReused=false;
    uint32_t gpuMaterialTables=0,gpuTablesReused=0,gpuMaterialImages=0,gpuMaterialInstances=0;
    uint32_t waterGpuSteps=0,waterShoal=0,waterHulls=0,waterTrailSegments=0,waterSprays=0,waterZones=0;
    bool oceanIndirect=false,oceanCompute=false,oceanHistoryEligible=false; // actual acceptance is per-pixel
    bool materialFitReused=false;
    VkExtent2D extent{}, renderExtent{}; // delivered pixels and internal shading grid
    uint64_t serial = 0, revision = 0, contentRevision = 0, tick = 0;
    uint32_t draws = 0, uploadedGeometryPages = 0, uploadedTexturePages = 0;
    uint32_t retiredGeometryPages = 0, retiredTexturePages = 0;
    uint64_t transferQueueBytes=0;
    uint32_t transferFamily=UINT32_MAX,culledPasses=0;
    uint64_t sharedAttachmentBytes=0;
    std::array<double,3> opaqueStagesMs{}; // surfaces, solid resolve, sky
    uint32_t spatialLeaves=0,spatialRejected=0,spatialRefits=0,spatialGpuVisible=0,gpuTierRequests=0;
    uint64_t spatialUploadBytes=0,clusterUploadBytes=0;
    uint32_t gpuResidentLodDraws=0,earthNodesRebuilt=0,earthLevelsUpdated=0,earthLevelsClassified=0;
    uint32_t terrainTextureUploads=0,terrainTextureReused=0,terrainTextureFeedback=0,terrainHeightBricks=0;
    uint32_t terrainProjectedTextures=0,generatedTerrainBricks=0;
    uint64_t terrainBuildInputBytes=0;
    uint64_t terrainTextureBytes=0,terrainTextureCapacity=0;
    uint32_t terrainTextureEvictions=0,terrainCoversBound=0;
    uint64_t terrainCandidateBytes=0,terrainStripBytes=0;
    bool terrainDeviceMapping=false;
    uint64_t geometryUploadBytes = 0, textureUploadBytes = 0;
    uint32_t solidInstances = 0, solidPagesUploaded = 0, solidPagesReused = 0;
    uint32_t solidHierarchyNodes = 0;
    uint64_t solidUploadBytes = 0;
    uint64_t terrainElevationBytes=0,terrainRequestBytes=0,terrainAverageBytes=0;
    uint32_t terrainDevicePages=0,terrainDeviceMisses=0,terrainDeviceEvicted=0,terrainDeviceResident=0;
    uint64_t solidPoolBytes=0,solidPoolPeakBytes=0,solidWorkingSetBytes=0,solidPageBudgetBytes=0;
    uint64_t solidHitBufferBytes=0,solidPoolCopyBytes=0;
    uint32_t solidPagesResident=0,solidPagesEvicted=0;
    bool solidDirectoryReused=false,solidPrimaryReused=false;
    std::vector<std::string> solidFallbackObjects;
    double gpuMs = 0.;
    uint64_t hostReadbackBytes=0;
    std::shared_ptr<ExternalDisplayBuffer> externalDisplay;
    // The same HDR scene was resolved into a second independently owned FD.
    bool sharedSceneOutput=false;
    // Device-wide allocator totals at submission, excluding swapchain/driver allocations.
    uint64_t gpuAllocatedBytes=0,gpuReservedBytes=0,gpuPeakReservedBytes=0;
    uint32_t gpuMemoryBlocks=0,gpuSuballocations=0,framesInFlight=0;
    std::optional<NativeVoxelCpuTiming> cpuTiming;
    std::vector<NativeVoxelPassTiming> gpuPassTimings;
    std::vector<float> rgba, depth, motion;
    std::vector<uint32_t> objectIds;
    // Scene exposure and the display transform have already been applied.
    std::vector<uint8_t> displayRgba;
    // A collected frame pins its immutable, fence-complete mapping. Copying
    // the frame extends the lease. Consumers use this accessor for both paths.
    std::shared_ptr<const uint8_t> mappedDisplay;
    std::span<const uint8_t> displayBytes() const {
        if(mappedDisplay)return {mappedDisplay.get(),size_t(extent.width)*extent.height*4};
        return displayRgba;
    }
    bool gpuDisplayConversion=false;
    // Entry zero is the background. IDs identify objects within this frame.
    std::vector<std::string> objects;
    uint32_t pendingLightingProbes=0,refreshedLightingProbes=0;
    uint32_t pendingLightingGeometry=0;
    uint32_t deferredLightingGeometry=0,deferredLightingTriangles=0;
    uint32_t solidProbePending=0,solidProbeRefreshed=0;
    uint32_t shadowPagesRequested=0,shadowPagesRedrawn=0,shadowPagesReused=0;
    uint32_t shadowPagesLit=0,shadowPagesMissing=0,shadowPagesEvicted=0;
    uint64_t shadowTrianglesSubmitted=0;
    uint32_t voxelShadowCasters=0,voxelShadowPageDraws=0;
    bool gpuCommandsReused=false;
    uint32_t gpuProjectionReuses=0;
    bool graphCacheHit=false,asyncEarth=false,earthGraphCacheHit=false;
    bool cloudShadowReused=false,skyRadianceReused=false;
    bool skyRadianceUsed=false,oceanSpectrumReused=false;
    bool cloudDensityUsed=false,cloudDensityReused=false,cloudOpticsUsed=false,cloudOpticsReused=false;
    uint32_t opticalTableUploadBytes=0;
    uint32_t importedImages=0,exportedImages=0,importedImageBytes=0;
    std::uint32_t computeClients=1,discoveryFallbacks=0,discoveryWaitUs=0;
    // Physical ledger and logical cache subsets overlap. Never sum the two.
    std::uint64_t globalResidentBytes=0,globalResidencyLimit=0;
    std::uint64_t terrainCacheBytes=0,geometryCacheBytes=0,textureCacheBytes=0,lightingCacheBytes=0;
    std::uint32_t residencyMembers=1,asyncRequests=0,readyOnArrival=0,directImages=0,avoidedCopyBytes=0;
    bool residencyPressure=false;
    std::uint64_t pageUploadBytesSaved=0,publisherCopyBytesSaved=0;
    std::uint32_t importedGeometryPages=0,importedTexturePages=0,importedTerrainPages=0;
    uint64_t adoptedSolidBytes=0,adoptedChartBytes=0,adoptedSpatialBytes=0;
    uint64_t solidCowBytes=0,chartCowBytes=0;
    uint64_t privateBrickBytes=0;
    uint64_t readReplicaBytes=0,readReplicaBudget=0;
    uint32_t readReplicaWaits=0,weatherCacheVersions=0,probeCacheVersions=0;
    uint32_t modelDevicePages=0,modelDeviceMisses=0;
    uint32_t brickPartitions=0;
    float qualityBudgetMs=0,solarDiskRangeM=0;
    uint8_t qualityTier=0;
    std::array<uint8_t,5> passTiers{};
    std::array<float,5> passCosts{},passCoverage{},passBudgets{};
    bool solarCacheHit=false;
    uint32_t retainedProbeBytes=0;
    bool expandedEdgeSampling=false;
    uint32_t solidBankDetaches=0,adoptedProbeBlocks=0;
    std::uint32_t sharedPageCount=0,pageTimelineWaits=0,assetWaitUs=0,localPageHits=0;
    std::uint64_t globalComputeBudgetBytes=0,autoExportsTotal=0;
    uint64_t computedResidentBytes=0,computedBudgetBytes=0;
    uint32_t cloudShadowTilesUpdated=0; // active 8x8 tiles, excludes atlas padding
    uint32_t terrainProbesReused=0,sharedLightingProbes=0,sharedSolidProbes=0,sharedShadowPages=0;
    uint32_t computeFamily=VK_QUEUE_FAMILY_IGNORED;
    uint32_t gpuClusterCandidates=0,gpuIndirectSlots=0,gpuIndirectBatches=0,gpuCountedSlots=0;
    uint32_t pendingGeometryPromotions=0;
    uint64_t plannedGeometryUploadBytes=0;
    bool uploadThrottled=false;
    uint64_t geometryUploadBudgetBytes=0, residentPageBytes=0, pageBudgetBytes=0, cloudTransportBytes=0;
    bool geometryBudgetOverflow=false;
    bool temporalResolved=false;
    bool fogHistoryReused=false;
    bool cloudTemporalResolved=false,cloudHistoryReused=false,cloudCheckerboard=false;
    uint32_t worldRadiancePatches=0;
    bool hybridLighting=false;
    bool radianceHistoryBound=false; // Previous GPU cache eligible. Individual samples can still reject it.
    uint64_t cloudRayQueueBytes=0;
    uint32_t cloudRaysIntegrated=0; // Available with GPU pass timings.
    std::array<uint32_t,6> cloudRayReasons{};
    uint32_t cloudVisibleObjects=0,cloudFieldObjects=0,cloudFieldUpdates=0;
    uint32_t cloudCoarseLightObjects=0; // horizontal light LOD, not occupancy or density LOD
};

// Convert a linear readback for a caller that needs a specific exposure.
// DisplayRgba8 callers receive the already mapped bytes in displayRgba.
std::vector<uint8_t> nativeSrgbPreview(const NativeVoxelFrame&,float exposure);
std::vector<uint8_t> nativeSrgbPreview(const NativeVoxelFrame&,float exposure,
    std::span<const uint8_t> premultipliedDisplayRgba);

enum class NativeVoxelReadback {
    AllAttachments, // Linear HDR, reverse Z, object IDs and motion.
    ColorOnly,      // Linear HDR only.
    DisplayRgba8,   // Owned sRGB vector with the current view exposure.
    MappedDisplay   // Bounded zero-copy lease, falling back to an owned vector.
};
constexpr bool isDisplayReadback(NativeVoxelReadback mode) {
    return mode==NativeVoxelReadback::DisplayRgba8||mode==NativeVoxelReadback::MappedDisplay;
}

class NativeVoxelRenderer {
public:
    // Expected maximum exposure guides radiance attachment precision, not the view exposure.
    explicit NativeVoxelRenderer(VkExtent2D);
    // For a dedicated offscreen host without measurement pipelines.
    // Optional larger presentation grid, used only for owning RGBA output.
    struct DisplayWorker { VkExtent2D presentationExtent{}; };
    NativeVoxelRenderer(VkExtent2D,DisplayWorker);
    NativeVoxelRenderer(VkExtent2D,float expectedExposure);
    NativeVoxelRenderer(VkExtent2D renderExtent,float expectedExposure,VkExtent2D outputExtent);
    NativeVoxelRenderer(VkExtent2D initialRenderExtent,std::shared_ptr<VulkanInstance>,
        std::shared_ptr<VulkanSurface>);
    NativeVoxelRenderer(VkExtent2D initialRenderExtent,std::shared_ptr<VulkanInstance>,
        std::shared_ptr<VulkanSurface>,float expectedExposure);
    ~NativeVoxelRenderer();
    NativeVoxelRenderer(const NativeVoxelRenderer&) = delete;
    NativeVoxelRenderer& operator=(const NativeVoxelRenderer&) = delete;

    // Publish a complete, immutable scene and return its completed readback.
    // Geometry/texture content and instance motion have independent lifetimes.
    NativeVoxelFrame render(const NativeVoxelScene&,const NativeVoxelView&,
        NativeVoxelReadback=NativeVoxelReadback::AllAttachments);
    // Up to two ordered submissions. Collect every result in FIFO order
    // before changing output modes. No scene/view references escape enqueue.
    // Subscribe immediately after enqueue. Empty on non-mapped readbacks,
    // CPU conversion or exhausted lease budget. collect() still retires the slot.
    std::shared_future<NativeDisplayCompletion> displayCompletion();
    void enqueue(const NativeVoxelScene&,const NativeVoxelView&,
        NativeVoxelReadback=NativeVoxelReadback::AllAttachments);
    // During preparation, deliver an already completed older submission on
    // the owner thread. The sink must not re-enter the renderer. Unfinished
    // frames remain in the ordinary FIFO. Never waits for GPU progress.
    using CompletionSink=std::function<void(NativeVoxelFrame&&)>;
    void enqueuePipelined(const NativeVoxelScene&,const NativeVoxelView&,NativeVoxelReadback,const CompletionSink&);
    // A paired SDK capture may replay an immutable selection for exactly
    // the same prepared scene. GPU handles and temporal histories stay local.
    using DisplaySelection=std::shared_ptr<const NativeDisplaySelection>;
    void enqueueDisplay(const NativeVoxelScene&,const NativeVoxelView&,DisplaySelection&,const CompletionSink&);
    std::shared_ptr<ExternalDisplayBuffer> createExternalDisplay();
    // Re-submit only after the consumer has signalled the return semaphore.
    void enqueueExternal(const NativeVoxelScene&,const NativeVoxelView&,std::shared_ptr<ExternalDisplayBuffer>,
                         std::shared_ptr<ExternalDisplayBuffer> mirror={});
    // Register immediately after enqueue. The callback only wakes the owner
    // and must never call renderer methods on the fence worker.
    void notifyOnCompletion(std::function<void()> wake);
    NativeVoxelFrame collect();
    // Non-blocking FIFO poll. An empty result leaves all queued slots intact.
    std::optional<NativeVoxelFrame> tryCollect();
    // Wait for the FIFO head only. Timeout leaves its frame and lease intact.
    std::optional<NativeVoxelFrame> collectFor(uint64_t timeoutNs);
    NativeVoxelPresentResult present(const NativeVoxelScene&,const NativeVoxelView&,VkExtent2D windowExtent,
        uint64_t acquireTimeoutNs=0,bool sampleGpu=false,bool latestOnly=false);
    void replaceSurface(std::shared_ptr<VulkanSurface>);
    void setOverlayFactory(NativeOverlayFactory);
    void setPresentationCallbacks(void* context,NativeVoxelPresentCallback before,NativeVoxelPresentCallback after);
    VkExtent2D renderExtent() const;
    void resetHistory();
    // Ordered offscreen views share device pages, never temporal inputs.
    // Switch after submission. Release only after collecting all frames.
    // Call before display submission. False means that the owner must
    // collect outstanding frames before changing the shared shading grid.
    bool trySetInteraction(const NativeVoxelView&,bool moving);
    void selectView(uint64_t key);
    void releaseView(uint64_t key);
    uint64_t terrainImageryBudgetBytes() const;
    void connectProducts(int socket,bool publisher);
    void prewarmProducts();
    foundation::DeviceId deviceId() const;
    const std::string& deviceName() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
