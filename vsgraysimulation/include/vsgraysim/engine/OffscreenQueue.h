#pragma once
#include <vsgraysim/adapters/NativeViewService.h>
#include <deque>
#include <future>
#include <functional>
#include <optional>
#include <mutex>
#include <set>

namespace vsgraysim::engine {
// A single owner thread submits all views of a scene. One publication feeds
// all unsectioned views. The caller keeps its session alive through drain().
class OffscreenQueue {
public:
    using Delivery=std::function<void(earth::NativeEarthViewFrame&,render::NativeVoxelFrame&&)>;
    explicit OffscreenQueue(VkExtent2D extent):extent_(extent){}
    // Called before opening the CPU world. The constructor only needs extent.
    void warmup();
    earth::NativeEarthViewFrame prepare(IViewService&,earth::NativeEarthViewRequest);
    // The caller must retain the session until the future is ready.
    // Only immutable snapshot requests without caller-owned bindings.
    std::future<earth::NativeEarthViewFrame> prepareAsync(IViewService&,earth::NativeEarthViewRequest);
    void submit(uint64_t slot,earth::NativeEarthViewFrame&& frame,bool cameraCut,Delivery deliver,
                std::shared_ptr<render::ExternalDisplayBuffer> surface={});
    // Only opt in for equivalent environment/configuration in one owner
    // iteration. The snapshot is retained through matching, never by address alone.
    void stage(uint64_t slot,earth::NativeEarthViewFrame&&,bool cameraCut,Delivery,
               std::shared_ptr<render::ExternalDisplayBuffer>,earth::NativeEarthViewRequest,
               std::function<void()> arm);
    // Join before building a second tile set. A miss leaves the callback
    // untouched so the caller can prepare an independent camera.
    bool join(uint64_t slot,const earth::NativeEarthViewRequest&,const Delivery&,
              const std::shared_ptr<render::ExternalDisplayBuffer>&,std::function<void()> arm);
    void flush();
    std::shared_ptr<render::ExternalDisplayBuffer> createExternalDisplay();
    // When enabled, call retireReady from the owner loop on each notification.
    // Normal camera motion never waits for another view's fence.
    void setWakeup(std::function<void()> wake) {wake_=std::move(wake);}
    void retireReady();
    bool busy(uint64_t slot) const;
    bool empty() const {return pending_.empty();}
    void drain();
    void release(uint64_t slot);
    bool full() const {return pending_.size()+size_t(staged_.has_value())>=2;}
    foundation::DeviceId deviceId() const {return renderer_?renderer_->deviceId():foundation::DeviceId{};}
private:
    struct Pending {
        uint64_t slot;
        earth::NativeEarthViewFrame frame;
        Delivery deliver;
        std::optional<uint64_t> peer;
    };
    struct Candidate {
        Pending input;
        bool cut;
        std::shared_ptr<render::ExternalDisplayBuffer> surface;
        earth::NativeEarthViewRequest request;
        std::function<void()> arm;
    };
    std::optional<Candidate> staged_;
    std::set<uint64_t> mirrored_;
    void launch(Candidate,std::optional<Candidate> peer={});
    void deliver(render::NativeVoxelFrame result);
    std::function<void()> wake_;
    VkExtent2D extent_;
    earth::NativeVoxelPublication publication_;
    earth::NativeTerrainPreparation preparedTerrain_;
    std::shared_ptr<render::NativeEarth::Group> terrain_=std::make_shared<render::NativeEarth::Group>();
    std::deque<Pending> pending_;
    void ensureRenderer();
    std::future<std::unique_ptr<render::NativeVoxelRenderer>> starting_;
    std::unique_ptr<render::NativeVoxelRenderer> renderer_;
    std::mutex publicationMutex_;
    struct PreparationLane;
    std::shared_ptr<PreparationLane> preparation_; // joins before publication storage is destroyed
};
}
