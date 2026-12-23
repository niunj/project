#pragma once
#include <vsgraysim/render/VulkanPlatform.h>
#include <string>

namespace vsgraysim::gpu_tasks {
enum class Role { View, Environment, Measurement };
struct Device {
    render::VulkanAdapter adapter;
    std::string uuid, name;
    uint64_t localBytes{}, freeBytes{};
    uint32_t queues{};
    bool timeline{}, atomicAdd{}, discrete{}, software{};
};
// Physical handles belong to the supplied instance. Persistent assignments use UUIDs.
std::vector<Device> devices(VkInstance,VkSurfaceKHR surface={});
Device choose(VkInstance,Role,VkSurfaceKHR surface={});
std::vector<Device> measurementDevices(VkInstance,bool requireAtomic);
struct Demand {
    bool requiresAtomic{};
    uint64_t reservedBytes{};
    double cost{};
};
// One ordered list of local UUIDs per stream group. The first entry owns
// this epoch, subsequent entries are recovery candidates.
std::vector<std::vector<std::string>> place(std::span<const Device>,std::span<const Demand>);
uint32_t queueCount(render::VulkanAdapter);
}
