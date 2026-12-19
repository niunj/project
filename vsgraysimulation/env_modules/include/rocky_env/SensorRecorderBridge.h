#pragma once
#include <rocky_env/GpuContext.h>
#include <vsgraysim/render/VulkanSceneDevice.h>
#include <vsg/vk/Device.h>

namespace rockyenv::sensor {
// The remaining command graphs need a single recorder identity per device,
// including the queue lock and device-indexed resource arrays.
struct SensorRecorderBridge {
    static vsg::ref_ptr<vsg::Device> attach(std::shared_ptr<vsgraysim::render::VulkanSceneDevice>,
                                            vsg::ref_ptr<vsg::Instance> instance={});
    static uint32_t queueFamily(vsg::Device&);
    static SensorDevicePtr share(vsg::Device*);
    static vsg::Device* recorder(const SensorDevice&);
};
inline vsg::Device* recordingDevice(const GpuContext& context) {
    auto session=context.session();
    return session?SensorRecorderBridge::recorder(*session):nullptr;
}
}
