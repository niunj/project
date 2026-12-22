#pragma once
#include <memory>
#include <functional>
#include <vsgraysim/engine/ComputedFrame.h>
#include <optional>
#include <vector>
#include <cstdint>
namespace vsgraysim::render {
struct NativeVoxelScene;
struct NativeVoxelView;
struct NativeDisplaySelection;
}
namespace vsgraysim::engine {
class DisplayQueue {
public:
    DisplayQueue();
    ~DisplayQueue();
    void connectProducts(int socket,bool publisher);
    void resetHistory();
    void setRenderScale(float);
    void prewarm(unsigned width,unsigned height);
    void prepare(unsigned width,unsigned height);
    bool accepts(unsigned width,unsigned height) const noexcept;
    using Selection=std::shared_ptr<const render::NativeDisplaySelection>;
    void submit(const render::NativeVoxelScene&,const render::NativeVoxelView&,unsigned width,unsigned height,
                const std::function<void()>& ready={},Selection* selection=nullptr);
    std::optional<std::vector<std::uint8_t>> collect(bool wait,sdk::ComputedFrame* products=nullptr,
                                                      sdk::ResidencyFrame* residency=nullptr,
                                                      sdk::SharedPageFrame* pages=nullptr,
                                                      sdk::DynamicPageFrame* dynamic=nullptr,
                                                      sdk::ResourcePlanFrame* plan=nullptr,
                                                      sdk::AdaptiveQualityFrame* quality=nullptr,
                                                      sdk::ShadingFrame* shading=nullptr);
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
