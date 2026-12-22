#pragma once
#include <vector>
#include <vsgraysim/engine/ComputedFrame.h>
#include <vsgraysim/engine/Interaction.h>
#include <vsgraysim/engine/WorldSession.h>

namespace vsgraysim::sdk {
struct Camera {
    // Metres in the world's east/up/south chart, or Earth-fixed coordinates.
    Vector eye{0,5,12},target{0,0,0},up{0,1,0};
    unsigned width=1280,height=720;
    double verticalFovDegrees=60,nearM=.1,farM=30000000;
    float exposure=1;
    bool earthFixed=false;
};
struct Frame {
    Version version;
    std::uint64_t serial;
    unsigned width,height;
    bool pendingTiles;
    std::string terrainError;
    std::vector<std::uint8_t> rgba;
};
// One per camera. A device is acquired lazily on first render.
class Viewport {
public:
    Viewport();
    ~Viewport();
    void configure(const std::string& earthCatalog,std::string_view environment="{}");
    void setCamera(const Camera&);
    void setResourcePriority(ResourcePriority);
    // Zero disables timing-based upgrades. This is a GPU target, not a
    // frame limiter or an end-to-end deadline.
    void setFrameBudgetMs(float);
    // 1 for interactive camera control, 2 (default) for pipelined rendering.
    // Drain accepted requests before switching. This never drops a frame.
    void setMaxFramesInFlight(unsigned count);
    // Shade at 50..100% per axis. History and returned pixels stay at
    // camera resolution. Drain pending frames before changing this setting.
    void setRenderScale(float);
    std::optional<ShadingFrame> shading(std::uint64_t displayedSerial) const;
    std::optional<AdaptiveQualityFrame> adaptiveQuality(std::uint64_t displayedSerial) const;
    std::optional<ResourcePlanFrame> resourcePlan(std::uint64_t displayedSerial) const;
    // Start Vulkan pipeline creation while loading the scene. First submit joins.
    void prewarmDevice();
    // Optional. Reserve all sibling views before the first LOD decision.
    void prepareDevice();
    // Offline workers only. Finish the surface index and vegetation bake
    // requested by the current view, without advancing imagery or simulation.
    void waitForSurfacePrewarm() const;
    // Dedicated connected AF_UNIX SOCK_SEQPACKET to a trusted worker on the
    // same GPU/build. Duplicates the descriptor. Pass -1 to disconnect.
    void connectProducts(int socket,bool publisher);
    // One or two ordered slots. A full queue or a resize with frames in flight
    // returns false without consuming a serial or changing selection history.
    // An accepted request pins the current world, camera and render settings.
    // Preparation and submission failures surface on poll in request order.
    // Keep submit/poll and mutations of this viewport on one owner thread.
    bool submit(const World&);
    std::optional<Frame> poll();
    Frame render(const World&); // synchronous convenience on an empty queue
    // Same owner thread. Re-render the displayed camera and immutable scene
    // inputs, including its tile selections. No pixel copy or history sharing.
    Frame renderFrom(const Viewport& source,std::uint64_t displayedSerial);
    std::optional<ComputedFrame> computedResources(std::uint64_t displayedSerial) const;
    std::optional<DynamicPageFrame> dynamicPages(std::uint64_t displayedSerial) const;
    std::optional<SharedPageFrame> sharedPages(std::uint64_t displayedSerial) const;
    std::optional<ResidencyFrame> residency(std::uint64_t displayedSerial) const;
    std::optional<BusinessFrame> business(std::uint64_t displayedSerial) const;
    engine::PickResult pick(std::uint64_t displayedSerial,engine::ViewPoint normalized) const;
private:
    std::optional<Frame> collect(bool wait);
    struct State;
    std::unique_ptr<State> state_;
};
}
