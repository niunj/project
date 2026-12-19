#pragma once
#include <rocky_env/SensorDevice.h>
#include <vsgraysim/render/VulkanSceneDevice.h>
#include <mutex>
namespace vsgraysim::render {class VoxelDeviceContext;}

namespace rockyenv::sensor {
// A window may already own its queue synchronization. Native-only sessions
// have no external queue, including during scene construction and readback.
struct ExternalQueue {
    virtual ~ExternalQueue()=default;
    virtual VkResult submit(const VkSubmitInfo&)=0;
    virtual VkResult waitIdle()=0;
};
struct SensorDevice::State {
    std::shared_ptr<vsgraysim::render::VoxelDeviceContext> context;
    std::shared_ptr<vsgraysim::render::VulkanSceneDevice> owned;
    VkDevice device{};
    VkPhysicalDevice physical{};
    std::mutex mutex;
    std::shared_ptr<ExternalQueue> recorder;
    uint32_t family;
    bool rt,atomic,timeline;
};
}
