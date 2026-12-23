#pragma once

#include <vsgraysim/earth/NativeVoxelPublication.h>
#include <vsgraysim/render/NativeVoxelQuery.h>
#include <vsgraysim/terrain/TerrainImageryStream.h>

namespace vsgraysim::earth {

enum class NativeEarthCameraFrame { EarthFixed,MeanEquatorialOfDate };

struct NativeEarthCamera {
    render::NativeEarthVector eye{},target{},up{0,0,1}; // geocentric metres and unit up
    float verticalFovRadians=1.04719755f;
    double nearM=.1,farM=30.e6;
    uint32_t width=1,height=1;
    NativeEarthCameraFrame frame=NativeEarthCameraFrame::EarthFixed;
    bool operator==(const NativeEarthCamera&) const=default;
};

struct NativeEarthOverlayOptions {
    bool referenceGrid=false;
    bool poseTracks=false;
    bool observedTracks=false;
    float minorStepM=10.f,majorStepM=100.f;
    bool operator==(const NativeEarthOverlayOptions&) const=default;
};

// Owner-thread cache, keyed by immutable snapshot identity, never just a tick.
struct NativeTerrainPreparation {
    std::weak_ptr<const VoxelSceneSnapshot> snapshot;
    render::NativeEarthSettings settings;
};

struct NativeEarthViewRequest {
    VoxelSceneSnapshotPtr snapshot;
    simcore::geo::GeoAnchor fallbackAnchor;
    NativeEarthCamera camera;
    bool globeOnly=false;
    bool includeGlobalContext=true;
    std::optional<render::NativeVoxelSection> section;
    NativeEarthOverlayOptions overlays;
    bool voxelColumns=false;
    double simulationSeconds=0.; // only used without an authoritative snapshot
    // Borrowed only during prepare(). Serialized sibling views can share an
    // immutable publication without sharing tile selection or picking history.
    NativeVoxelPublication* publication=nullptr;
    std::shared_ptr<render::NativeEarth::Group> terrainGroup;
    NativeTerrainPreparation* sharedTerrain=nullptr;
    // Owner-thread presentation bindings. Each camera owns its promotion
    // history. Equal snapshots alone cannot make two bindings interchangeable.
    std::shared_ptr<terrain::TerrainImageryStream> imagery;
    uint64_t imageryBudgetBytes=UINT64_MAX;
    std::shared_ptr<const render::NativeWaterAppearance> waterAppearance;
    std::optional<nature::Profile> natureOverride;
    // Transient camera motion only. Captures, picks and settled views retain
    // the normal streaming policy. Does not enter scene or snapshot identity.
    bool navigating=false;
};

struct NativeEarthViewFrame {
    render::NativeVoxelScene scene;
    render::NativeVoxelView view;
    std::optional<render::NativeEarthStats> tiles;
    std::optional<NativeVoxelPublicationStats> publication;
    uint64_t groundRevision=0;
    bool pendingTiles=false, drawable=false;
    // Metadata from the same immutable publication as the visible overlay.
    nlohmann::json radioValidation;
    std::string terrainError;
    std::vector<std::string> solidFallbackObjects;
    std::optional<terrain::TerrainImageryStream::Stats> imagery;
    bool navigating=false;
};

// Only a bounded pose correction on a navigational preview. The next
// settled frame always runs ordinary selection for the exact camera.
bool lateLatchNativeCamera(NativeEarthViewFrame&,const NativeEarthCamera& prepared,
                           const NativeEarthCamera& latest);

std::optional<render::NativeVoxelQueryHit> pickNativeEarthSolid(
    const NativeEarthViewFrame&,const NativeEarthCamera&,double x,double y);

// Adapts a published world to one camera. Platform code owns input, window
// or encoder, and simulation subscriptions. This session owns tile selection,
// snapshot-to-render publication and evaluation of the common environment.
class NativeEarthViewSession {
public:
    NativeEarthViewSession();
    ~NativeEarthViewSession();
    NativeEarthViewSession(const NativeEarthViewSession&)=delete;
    NativeEarthViewSession& operator=(const NativeEarthViewSession&)=delete;

    void configure(std::filesystem::path globalCatalog,const nlohmann::json& sky={},const nlohmann::json& clouds={},
                   const nlohmann::json& ocean={});
    NativeEarthViewFrame prepare(const NativeEarthViewRequest&);
    void waitForSurfacePrewarm() const;

private:
    struct State;
    std::unique_ptr<State> state_;
};

}
