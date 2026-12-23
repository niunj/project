#pragma once
#include <vulkan/vulkan.h>
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace vsgraysim::render { class VoxelDeviceContext; }
namespace vsgraysim::gpu_tasks {
// Resource numbers are local to one immutable scene snapshot. Intervals are
// half open, in units chosen by the caller (image rows, bricks, bytes...).
struct Access {
    uint64_t resource;
    bool write;
    uint64_t begin=0,end=UINT64_MAX;
};
struct Task {
    std::vector<Access> access;
    std::function<void(VkCommandBuffer)> record;
    std::vector<uint32_t> after;
    uint64_t cost=1;
    int priority=0;
    int lane=-1;
};
struct Step {
    uint32_t task,lane;
    std::vector<uint32_t> dependencies;
};
struct Strip {uint32_t first,count;};
std::vector<Strip> splitRows(uint32_t height,uint32_t parts,uint32_t alignment=8);
std::vector<Step> schedule(std::span<const Task>,uint32_t queues);

// One nonblocking graph in flight per arena. Keep referenced resources alive
// until wait returns true. A second arena may submit an independent snapshot.
// External producers and consumers on lane zero are ordered by entry and join.
class TaskRuntime {
public:
    explicit TaskRuntime(std::shared_ptr<render::VoxelDeviceContext>);
    ~TaskRuntime();
    TaskRuntime(const TaskRuntime&)=delete;
    struct Stats { uint32_t tasks{},activeQueues{},submissions{}; };
    Stats enqueue(std::span<const Task>,VkCommandBuffer finalCopy={});
    bool wait(uint64_t timeoutNs=UINT64_MAX);
    uint32_t lanes() const;
private:
    struct State;
    std::unique_ptr<State> state;
};
}
