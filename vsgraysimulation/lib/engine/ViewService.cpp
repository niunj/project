#include <vsgraysim/adapters/NativeViewService.h>
#include <vsgraysim/render/PublishedCloudVolume.h>
#include <deque>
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
public:
    void configure(std::filesystem::path path,const nlohmann::json& sky,
                   const nlohmann::json& clouds,const nlohmann::json& ocean) override {
        session.configure(std::move(path),sky,clouds,ocean);
    }
    earth::NativeEarthViewFrame prepare(const earth::NativeEarthViewRequest& input) override {
        return session.prepare(input);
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
        result=renderer.present(frame.scene,frame.view,extent,4'000'000u,measure);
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
