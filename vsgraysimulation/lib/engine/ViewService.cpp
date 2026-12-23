#include <vsgraysim/adapters/NativeViewService.h>
#include <vsgraysim/render/PublishedCloudVolume.h>
#include <deque>
#include <chrono>
#include <utility>
#include <vsgraysim/task_runtime/TaskExecutor.h>
#include <vsgraysim/core/Types.h>

namespace vsgraysim::engine {
namespace {
class View final : public IViewService {
    earth::NativeEarthViewSession session;
    struct Presented {
        core::FrameSerial serial;
        earth::NativeEarthCamera camera;
        earth::NativeEarthViewFrame frame;
    };
    std::deque<Presented> history;
    using TerrainLane=tasks::TaskExecutor<1>;
    std::optional<TerrainLane> terrain;
    earth::NativeEarthViewRequest previous;
    std::future<earth::NativeEarthViewFrame> preparing;
    void discardPending() {
        if(!preparing.valid())return;
        preparing.wait();
        preparing={};
        previous={};
    }
public:
    void configure(std::filesystem::path path,const nlohmann::json& sky,
                   const nlohmann::json& clouds,const nlohmann::json& ocean) override {
        discardPending();
        session.configure(std::move(path),sky,clouds,ocean);
    }
    earth::NativeEarthViewFrame prepare(const earth::NativeEarthViewRequest& input) override {
        discardPending();
        return session.prepare(input);
    }
    std::optional<earth::NativeEarthViewFrame> prepareInteractive(
        const earth::NativeEarthViewRequest& input,earth::NativeEarthCamera& preparedCamera) override {
        // External mutable bindings are borrowed for a synchronous call only.
        if(!input.snapshot||input.publication||input.sharedTerrain||input.terrainGroup||input.imagery||
           input.section||input.globeOnly) {
            preparedCamera=input.camera;
            return prepare(input);
        }
        std::optional<earth::NativeEarthViewFrame> ready;
        if(preparing.valid()) {
            if(preparing.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return {};
            auto prior=std::exchange(previous,{});
            if(prior.snapshot==input.snapshot&&prior.camera.width==input.camera.width&&
               prior.camera.height==input.camera.height&&prior.overlays==input.overlays&&
               prior.navigating==input.navigating&&prior.includeGlobalContext==input.includeGlobalContext&&prior.voxelColumns==input.voxelColumns&&
               prior.natureOverride==input.natureOverride&&prior.waterAppearance==input.waterAppearance) {
                ready=preparing.get();
                preparedCamera=prior.camera;
                if(prior.camera==input.camera)return ready;
                if(earth::lateLatchNativeCamera(*ready,prior.camera,input.camera)){
                    preparedCamera=input.camera;
                    return ready;
                }
            } else preparing={};
        }
        // Coalesce all navigation events since the previous job. Never
        // enqueue one terrain build per mouse event or borrow a Qt object.
        if(!terrain)terrain.emplace(TerrainLane::Policy{1,{1},{0},1});
        previous=input;
        preparing=terrain->submit(0,[this,input]{return session.prepare(input);});
        return ready;
    }
    void abandonInteractive() override {
        if(!preparing.valid())return;
        previous={};
        if(preparing.wait_for(std::chrono::seconds(0))==std::future_status::ready)preparing={};
    }
    void retain(uint64_t serial,const earth::NativeEarthCamera& camera,earth::NativeEarthViewFrame&& frame) override {
        if(!frame.view.section){history.clear();return;}
        if(!history.empty()&&serial<=history.back().serial.value)history.clear();
        history.push_back({core::FrameSerial(serial),camera,std::move(frame)});
        if(history.size()>4)history.pop_front();
    }
    PickResult pickDisplayed(uint64_t serial,ViewPoint point) const override {
        for(const auto& entry:history)
            if(entry.serial==core::FrameSerial(serial))return pick(entry.frame,entry.camera,point);
        return {};
    }
    Presentation present(render::NativeVoxelRenderer& renderer,earth::NativeEarthViewFrame& frame,
                         VkExtent2D extent,bool measure,float budgetMs) override {
        frame.view.frameBudgetMs=budgetMs;
        Presentation delivery;
        auto& result=delivery.result;
        result=renderer.present(frame.scene,frame.view,extent,4'000'000u,measure,frame.navigating);
        switch(result.status) {
        case VK_SUCCESS:
        case VK_SUBOPTIMAL_KHR:
            delivery.presented=true;
            delivery.pending=frame.pendingTiles||result.pendingLightingGeometry!=0||
                (result.pendingLightingProbes!=0&&result.refreshedLightingProbes!=0)||
                (result.pendingGeometryPromotions!=0&&result.geometryStreamingProgress);
            break;
        case VK_NOT_READY:
        case VK_TIMEOUT:
        case VK_ERROR_OUT_OF_DATE_KHR:
            delivery.pending=true;
            break;
        default:
            throw std::runtime_error("native Vulkan presentation reported VkResult "+std::to_string(result.status));
        }
        return delivery;
    }
    render::NativeVoxelFrame capture(render::NativeVoxelRenderer& renderer,
                                     const earth::NativeEarthViewFrame& frame) override {
        return renderer.render(frame.scene,frame.view,render::NativeVoxelReadback::DisplayRgba8);
    }
};
}
std::unique_ptr<IViewService> createView() { return std::make_unique<View>(); }
PickResult IViewService::pick(const earth::NativeEarthViewFrame& frame,
    const earth::NativeEarthCamera& camera,ViewPoint point) {
    const auto hit=earth::pickNativeEarthSolid(frame,camera,point.x,point.y);
    if(!hit)return {PickResult::Status::Miss,frame.scene.revision,{}};
    return {PickResult::Status::Hit,frame.scene.revision,frame.scene.solids.at(hit->instance).object,
            hit->coordinate,hit->cap,hit->cell.rgba};
}
ViewDiagnostics IViewService::diagnostics(const earth::NativeEarthViewFrame& frame) {
    return {frame.scene.tick,frame.scene.revision,frame.scene.contentRevision,frame.groundRevision,
            frame.tiles?frame.tiles->tiles:0u,frame.pendingTiles,
            frame.view.publishedCloud?frame.view.publishedCloud->sha256:std::string{}};
}
}
