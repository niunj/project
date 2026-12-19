#pragma once
#include <vulkan/vulkan.h>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace vsgraysim::render {
struct UiDevice {
    VkInstance instance;
    VkPhysicalDevice physical;
    VkDevice device;
    uint32_t family;
    VkQueue queue;
    VkRenderPass pass;
    uint32_t minimumImages, images;
    VkSampleCountFlagBits samples;
    std::mutex* queueMutex;
};

// Lifetime belongs to one render pass generation. Caller retires the generation
// after its final submission fence. No Qt, scene nodes or swapchain ownership.
class VulkanUiPass {
public:
    VulkanUiPass(const UiDevice&,const std::string& font);
    ~VulkanUiPass();
    void record(VkCommandBuffer,VkExtent2D,double pixelRatio,const std::function<void()>& draw);
    bool input(const std::function<bool()>& event);
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
