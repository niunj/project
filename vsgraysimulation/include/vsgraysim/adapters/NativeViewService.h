#pragma once
#include <vsgraysim/engine/Interaction.h>
#include <vsgraysim/earth/NativeEarthViewSession.h>
#include <vsgraysim/render/NativeVoxelRenderer.h>

namespace vsgraysim::engine {
// Render-owner interface. A host owns its surface, one session per camera.
// Only the frame identity and pixel coordinates cross a transport boundary.
struct ViewDiagnostics {
    uint64_t tick, revision, contentRevision, groundRevision;
    size_t terrainTiles;
    bool pendingTiles;
    std::string cloudHash;
};
struct Presentation {
    render::NativeVoxelPresentResult result;
    bool presented=false, pending=false;
};
class IViewService {
public:
    virtual ~IViewService()=default;
    virtual void configure(std::filesystem::path catalog,const nlohmann::json& sky={},
        const nlohmann::json& clouds={},const nlohmann::json& ocean={})=0;
    virtual earth::NativeEarthViewFrame prepare(const earth::NativeEarthViewRequest&)=0;
    // One camera in flight for a pinned world. While it is being prepared,
    // the host keeps presenting its last frame. For continuous motion the
    // returned camera is authoritative for picking, not the latest input.
    virtual std::optional<earth::NativeEarthViewFrame> prepareInteractive(
        const earth::NativeEarthViewRequest&,earth::NativeEarthCamera& preparedCamera)=0;
    // Invalidate obsolete motion without blocking on the worker.
    virtual void abandonInteractive()=0;
    virtual Presentation present(render::NativeVoxelRenderer&,earth::NativeEarthViewFrame&,
        VkExtent2D extent,bool measure,float budgetMs)=0;
    virtual render::NativeVoxelFrame capture(render::NativeVoxelRenderer&,const earth::NativeEarthViewFrame&)=0;
    // Only retain a frame after successful delivery. A stale serial never
    // silently selects an object from a newer camera or world.
    virtual void retain(uint64_t serial,const earth::NativeEarthCamera&,earth::NativeEarthViewFrame&&)=0;
    virtual PickResult pickDisplayed(uint64_t serial,ViewPoint point) const=0;
    static PickResult pick(const earth::NativeEarthViewFrame&,const earth::NativeEarthCamera&,ViewPoint);
    static ViewDiagnostics diagnostics(const earth::NativeEarthViewFrame&);
};
std::unique_ptr<IViewService> createView();
}
