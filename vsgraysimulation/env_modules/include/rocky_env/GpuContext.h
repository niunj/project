#pragma once
#include <rocky_env/SensorDevice.h>
#include <vsg/core/ref_ptr.h>
#include <memory>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>
namespace vsg { class CommandGraph; class Buffer; class ImageView; }
namespace rockyenv::sensor {
/// One synchronous, window/surface/swapchain-free Vulkan execution domain.
/// The batch retires its timeline value before buffers or scene instances are reused.
class GpuContext {
public:
    GpuContext();
    ~GpuContext();
    void initialize(bool validation=false,SensorDevicePtr shared_device=nullptr);
    SensorDevicePtr session() const;
    uint32_t queueFamily() const;
    bool rayTracing() const;
    bool radarSupported() const;
    const std::string& deviceName() const;
    void compile(vsg::ref_ptr<vsg::CommandGraph> graph);
    void execute(vsg::ref_ptr<vsg::CommandGraph> graph);
    // Callers freeze all shared resources until completion. Separate sensor
    // outputs/UBOs remain independent; incompatible truth must flush first.
    void executeBatch(const std::vector<vsg::ref_ptr<vsg::CommandGraph>>& graphs);
    struct Readback {
        vsg::ImageView* image=nullptr;
        vsg::Buffer* buffer=nullptr;
        VkImageLayout layout=VK_IMAGE_LAYOUT_GENERAL;
        VkDeviceSize bytes=0;
        void* destination=nullptr;
    };
    void readbackBatch(const std::vector<Readback>&);
    uint64_t executionSubmissions()const;
    void waitIdle();
    void clearGraphs();
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
