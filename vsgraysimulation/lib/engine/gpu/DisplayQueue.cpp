#include "DisplayQueue.h"
#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <stdexcept>

namespace vsgraysim::engine {
struct DisplayQueue::State {
    std::unique_ptr<render::NativeVoxelRenderer> device;
    unsigned width=0,height=0,queued=0;
};
DisplayQueue::DisplayQueue():state_(std::make_unique<State>()){}
DisplayQueue::~DisplayQueue()=default;
void DisplayQueue::resetHistory() {
    if(state_->queued)throw std::logic_error("history reset while rendering");
    if(state_->device)state_->device->resetHistory();
}
bool DisplayQueue::accepts(unsigned w,unsigned h) const noexcept {
    const auto& s=*state_;
    return !s.queued||(s.queued<2&&s.width==w&&s.height==h);
}
void DisplayQueue::submit(const render::NativeVoxelScene& scene,const render::NativeVoxelView& view,unsigned w,unsigned h) {
    auto& s=*state_;
    if(!accepts(w,h))throw std::logic_error("collect pending display frames first");
    if(!s.device||w!=s.width||h!=s.height) {
        s.device=std::make_unique<render::NativeVoxelRenderer>(VkExtent2D{w,h},render::NativeVoxelRenderer::DisplayWorker{});
        s.width=w;
        s.height=h;
    }
    s.device->enqueue(scene,view,render::NativeVoxelReadback::DisplayRgba8);
    ++s.queued;
}
std::optional<std::vector<std::uint8_t>> DisplayQueue::collect(bool wait) {
    auto& s=*state_;
    if(!s.queued)return {};
    auto out=wait?std::optional{s.device->collect()}:s.device->tryCollect();
    if(!out)return {};
    --s.queued;
    return std::move(out->displayRgba);
}
}
