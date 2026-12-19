#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>
#include <cmath>
#include <chrono>
#include <span>
#include <vector>
#include <compare>
#include <memory>
#include <optional>
#include <stdexcept>

namespace vsgraysim::render {

// Two level-zero hemispheres, north-first rows, matching EarthTileAddress.
struct NativeEarthAddress {
    static constexpr uint32_t maximumLevel=22;
    uint32_t level = 0, x = 0, y = 0;
    auto operator<=>(const NativeEarthAddress&) const = default;
    static NativeEarthAddress at(double latitude,double longitude,uint32_t level);
    NativeEarthAddress parent() const;
};

struct NativeEarthRegion {
    double north, south, west, east;
    bool operator==(const NativeEarthRegion&) const = default;
};

inline NativeEarthRegion nativeEarthRegion(NativeEarthAddress address) {
    if(address.level>NativeEarthAddress::maximumLevel||address.x>=(2u<<address.level)||address.y>=(1u<<address.level))
        throw std::invalid_argument("invalid native Earth tile address");
    const auto span=std::ldexp(180.,-int(address.level));
    return {90.-address.y*span,90.-(address.y+1)*span,-180.+address.x*span,-180.+(address.x+1)*span};
}

using NativeEarthVector = std::array<double,3>;
struct NativeEarthChart {
    NativeEarthVector origin, east, up, south;
    NativeEarthVector toLocal(const NativeEarthVector& ecef) const;
    NativeEarthVector toEcef(const NativeEarthVector& local) const;
    bool operator==(const NativeEarthChart&) const = default;
};

// Latitude, longitude, ellipsoidal height and clockwise grid heading.
NativeEarthChart nativeEarthChart(const std::array<double,4>& anchor);
NativeEarthVector nativeEarthEcef(double latitude,double longitude,double ellipsoidHeight);

enum class NativeEarthHeightLayout { GridVertices, CellCenters };

struct NativeEarthCharts;
struct NativeEarthTile {
    uint64_t revision = 0;
    uint32_t width = 0, height = 0;
    NativeEarthHeightLayout layout = NativeEarthHeightLayout::GridVertices;
    // North-first metres above the WGS84 ellipsoid. NaN marks NoData. Adjacent
    // edge-inclusive grids at one LOD must agree on their shared samples.
    std::vector<float> heights;
    NativeTexturePage imagery;
    // Actual DEM file level, including inherited data. UINT32_MAX denotes
    // an unreported source level (for example an application-owned tile).
    uint32_t elevationSourceLevel=UINT32_MAX;
    // Survey DSMs can contain a flattened mean sea surface. Opt in only for
    // measured regional pages to suppress a duplicate visual water surface.
    float flattenedSeaToleranceM=0.f;
    // Native volume catalogs publish canonical occupied height intervals.
    // Offsets are row-major cell-prefix indices into the [bottom,top) runs.
    // Raster catalogs leave both arrays empty and publish only their surface.
    std::vector<uint32_t> columnOffsets;
    std::vector<std::array<float,2>> occupiedRuns;
    // Original vertical cell size. Zero for catalogs without a certified grid.
    double occupiedStepM=0.;
    // Optional immutable imagery prepared by the decoder. It is never
    // serialized or used as a source of occupancy or physical material.
    std::shared_ptr<const NativeEarthCharts> preparedCharts;
};

class NativeEarthTileSource {
public:
    virtual ~NativeEarthTileSource() = default;
    virtual uint32_t maxLevel() const = 0;
    virtual uint64_t generation() const {return 0;}
    // True only if edits and catalog changes always invalidate generation().
    virtual bool immutableGeneration() const {return false;}
    // A source with holes should override this to avoid requests that cannot
    // become resident. Coverage is independent of residency.
    virtual bool contains(NativeEarthAddress address) const {return address.level<=maxLevel();}
    // Can stop refinement where the source has only inherited parent data.
    // Neighbouring tiles may still be available as coarse-transition pages.
    virtual bool mayRefine(NativeEarthAddress address) const {return address.level<maxLevel();}
    // Publish completed I/O before producing a cover. Requests accumulated
    // while traversing the cover are dispatched together after selection.
    struct StreamWindow {
        std::vector<NativeEarthAddress> unavailable; // resident or being decoded
        std::optional<NativeEarthRegion> detail;
        uint32_t fallbackMaxLevel=NativeEarthAddress::maximumLevel;
        float maximumAbsHeightM=100000.f;
        bool includesSeaLevel=false; // every height envelope contains ellipsoidal zero
        uint32_t residentCapacity=0; // Unknown capacity leaves the geometric rings unrestricted.
    };
    // A snapshot only. Do not touch the source LRU for a speculative query.
    virtual StreamWindow streamingWindow() const {return {};}
    virtual bool usesDefaultLodError() const {return false;}
    virtual void retainWorkingSet(const std::vector<NativeEarthAddress>&) {}
    virtual void prefetchPage(NativeEarthAddress address,double priority) {request(address,priority);}
    struct PageHint {NativeEarthAddress key;double priority;};
    virtual uint32_t prefetchBatch(std::span<const PageHint> hints,uint32_t limit) {
        uint32_t count=0;
        for(auto hint:hints) {
            if(count>=limit)break;
            if(resident(hint.key))continue;
            prefetchPage(hint.key,hint.priority);
            ++count;
        }
        return count;
    }
    virtual void enableColumnPreparation() {}
    virtual void beginSelection() {}
    // Mark immutable pages served from a retained cut without taking
    // the source lock once for each sibling transaction.
    virtual void touchRetained(std::span<const NativeEarthAddress>) {}
    virtual void endSelection() {}
    // Optional progress pump for captures waiting for a complete cover.
    // Interactive views never block here.
    virtual bool pumpRequests(std::chrono::steady_clock::time_point) {return false;}
    virtual std::shared_ptr<const NativeEarthTile> resident(NativeEarthAddress) const = 0;
    // One catalog lock for a complete GPU-selected sibling group.
    using Siblings=std::array<std::shared_ptr<const NativeEarthTile>,4>;
    virtual Siblings residentGroup(const std::array<NativeEarthAddress,4>& keys,uint32_t mask) const {
        Siblings result;
        for(unsigned i=0;i<4;++i)if(mask&(1u<<i))result[i]=resident(keys[i]);
        return result;
    }
    // The source owns I/O and should coalesce repeated requests for one address.
    virtual void request(NativeEarthAddress,double priority) {(void)priority;}
    // A supplied range must include every possible surface within the region.
    virtual std::optional<std::array<double,2>> heightBounds(NativeEarthAddress) const {return {};}
    // A source may supply a conservative source-data error, in metres. Unknown
    // error falls back to a geometric upper estimate for the tile.
    virtual std::optional<double> geometricError(NativeEarthAddress) const {return {};}
};

struct NativeEarthView {
    NativeMatrix viewProjection;
    NativeVec3 eye;
    uint32_t heightPixels = 720;
    float verticalFovRadians = 1.04719755f;
};

struct NativeEarthSettings {
    uint32_t maxVisibleTiles = 96;
    uint32_t maxLevel = 22;
    float pixelError = 2.f;
    uint64_t meshCacheBytes = 128ULL*1024*1024;
    // Set only for a patch already covered by ready local terrain in the
    // same scene version. A west edge greater than east wraps the date line.
    std::optional<NativeEarthRegion> replacedSurface;
    struct ChartSurface {
        struct EdgeSample {float height;NativeVec3 normal;};
        using EdgeProfiles=std::array<std::vector<EdgeSample>,4>; // west, east, north, south
        NativeEarthChart chart;
        double minX, maxX, minZ, maxZ, minY;
        double transitionM=0.;
        uint64_t surfaceRevision=0;
        std::shared_ptr<const EdgeProfiles> edges;
        bool operator==(const ChartSurface&) const = default;
    };
    std::vector<ChartSurface> localTerrain;
    // Prefer the sparse solid query for sufficiently local DEM charts.
    // Conservative fallback for masks, mixed shorelines and irregular grids.
    bool voxelColumns=false;
    uint64_t columnBudgetBytes=32ull<<20;
    // Limit new child admissions during interactive cuts. Zero and locked
    // capture allow arbitrary refinement. A sibling group is indivisible.
    uint32_t activationBudget=0;
};

struct NativeEarthStats {
    uint32_t tiles = 0, requests = 0, frustumCulled = 0, horizonCulled = 0;
    uint32_t residentFallbacks = 0, budgetFallbacks = 0, seamFallbacks = 0, reusedMeshes = 0;
    uint64_t triangles = 0;
    uint32_t sharedMeshes=0,sharedWorkingSet=0,mergedRequests=0;
    uint32_t forecastHits=0,gpuCandidates=0,gpuRequests=0;
    uint32_t gpuGroups=0,gpuBranches=0;
    uint32_t historyHits=0,retainedSiblingGroups=0;
    uint64_t historyBytes=0;
    uint32_t gpuRetained=0,gpuInterior=0,gpuResolved=0,preparedChartTiles=0;
    uint32_t activatedTiles=0,deferredSplits=0,gpuPriorityTiles=0;
    bool reusedCover=false;
    uint32_t gpuCulled=0, gpuLodStops=0, gpuLodSplits=0, columnTiles=0, columnPages=0;
    uint64_t columnBytes=0;
    uint32_t directSeaTiles=0; // newly prepared grids represented entirely by the ocean
    // Capture host measurements, separate from renderer and GPU timings.
    uint32_t selectionRetries=0;
    double selectionMs=0.,ioWaitMs=0.;
    // Only time in mesh jobs. Producer selection and consumer wait overlap.
    double geometryBuildMs=0.,publishWaitMs=0.;
    bool asyncBuild=false;
};

// Converts a ready geographic tile cover to the same draw records as every
// other surface. The selected cover never draws a parent over its children.
class NativeEarth {
    struct State;
public:
    // One serialized render owner. Membership is weak so closing a camera
    // cannot retain its source, selection, mesh cache or request mailboxes.
    class Group {
        friend class NativeEarth;
        friend struct State;
        std::vector<std::weak_ptr<State>> views;
        uint64_t turn=0;
    };
    void setGroup(const std::shared_ptr<Group>&);
    NativeEarth();
    ~NativeEarth();
    NativeEarth(const NativeEarth&) = delete;
    NativeEarth& operator=(const NativeEarth&) = delete;

    NativeEarthStats append(NativeVoxelScene&,NativeEarthTileSource&,const NativeEarthView&,
                            const NativeEarthSettings& = {});
    // A pending result leaves the destination scene untouched. On deadline
    // use append() to publish the best available balanced cover.
    NativeEarthStats appendWhenReady(NativeVoxelScene&,NativeEarthTileSource&,const NativeEarthView&,
                                     const NativeEarthSettings&);
    // Run the same balanced selection without publishing meshes or changing
    // the current camera's LOD hysteresis. Call only after foreground demand.
    NativeEarthStats prefetch(const NativeVoxelScene&,NativeEarthTileSource&,const NativeEarthView&,
                              const NativeEarthSettings& = {});
private:
    NativeEarthStats select(NativeVoxelScene&,NativeEarthTileSource&,const NativeEarthView&,
                            const NativeEarthSettings&,bool forecast,bool defer=false);
    std::shared_ptr<State> state_;
};

}
