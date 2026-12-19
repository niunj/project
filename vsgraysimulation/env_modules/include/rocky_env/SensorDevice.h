#pragma once
#include <memory>
#include <vulkan/vulkan.h>

namespace rockyenv::sensor {
class SensorDevice;
using SensorDevicePtr=std::shared_ptr<const SensorDevice>;

// A session, including background topology builds, retains the same device
// and synchronized queue as its host. Independent sessions may own a GPU.
class SensorDevice {
public:
    static SensorDevicePtr create(bool validation=false);
    VkDevice vk() const;
    VkPhysicalDevice physical() const;
    uint32_t queueFamily() const;
    VkResult submit(const VkSubmitInfo&) const;
    bool timeline() const;
    VkResult waitIdle() const;
    bool rayTracing() const;
    bool sharedFloatAdd() const;
private:
    friend struct SensorRecorderBridge;
    struct State;
    explicit SensorDevice(std::shared_ptr<State>);
    std::shared_ptr<State> state_;
};
}
