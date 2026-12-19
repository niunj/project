#pragma once
#include <memory>
#include <optional>
#include <vector>
#include <cstdint>
namespace vsgraysim::render {
struct NativeVoxelScene;
struct NativeVoxelView;
}
namespace vsgraysim::engine {
class DisplayQueue {
public:
    DisplayQueue();
    ~DisplayQueue();
    void resetHistory();
    bool accepts(unsigned width,unsigned height) const noexcept;
    void submit(const render::NativeVoxelScene&,const render::NativeVoxelView&,unsigned width,unsigned height);
    std::optional<std::vector<std::uint8_t>> collect(bool wait);
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
