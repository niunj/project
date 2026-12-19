#include <vsgraysim/world/WorldRuntime.h>
#include <stdexcept>

namespace vsgraysim::world {
ReadFrame WorldRuntime::read() const noexcept {
    return std::atomic_load_explicit(&latest_,std::memory_order_acquire);
}
void WorldRuntime::publish(Snapshot scene,nlohmann::json platforms,nlohmann::json presentation,nlohmann::json equipment) {
    if(!scene)throw std::invalid_argument("world publication requires a snapshot");
    const auto last=read();
    auto frame=std::make_shared<const SimulationFrame>(std::move(scene),std::move(platforms),std::move(presentation));
    std::atomic_store_explicit(&latest_,std::make_shared<const Publication>(std::move(frame),std::move(equipment),last?last->serial+1:1),
                  std::memory_order_release);
}
bool WorldRuntime::refresh(const Snapshot& scene,nlohmann::json equipment) {
    auto last=read();
    if(!last||last->frame->scene!=scene||last->equipment==equipment)return false;
    auto next=std::make_shared<const Publication>(last->frame,std::move(equipment),last->serial+1);
    return std::atomic_compare_exchange_strong(&latest_,&last,std::move(next));
}
}
