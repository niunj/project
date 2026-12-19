#pragma once
#include <atomic>
#include <memory>
#include <cstdint>
#include <nlohmann/json.hpp>

namespace vsgraysim::earth { struct VoxelSceneSnapshot; }

namespace vsgraysim::world {
// The owner writes at the timing bus boundary. Observers pin one generation
// across rendering, interaction and business queries, without owning the bus.
using Snapshot=std::shared_ptr<const earth::VoxelSceneSnapshot>;
struct SimulationFrame {
    Snapshot scene;
    nlohmann::json platforms,presentation;
};
struct Publication {
    std::shared_ptr<const SimulationFrame> frame;
    nlohmann::json equipment;
    // May change at a paused tick when measurement results arrive.
    std::uint64_t serial;
};
using ReadFrame=std::shared_ptr<const Publication>;
class WorldRuntime final {
public:
    ReadFrame read() const noexcept;
    void publish(Snapshot,nlohmann::json platforms,nlohmann::json presentation,nlohmann::json equipment);
    bool refresh(const Snapshot&,nlohmann::json equipment);
    bool paused() const noexcept {return paused_.load();}
    void setPaused(bool paused) noexcept {paused_.store(paused);}
private:
    ReadFrame latest_;
    std::atomic<bool> paused_{true};
};
}
