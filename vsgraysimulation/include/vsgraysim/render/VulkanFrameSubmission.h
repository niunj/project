#pragma once

#include <vulkan/vulkan.h>
#include <vector>

namespace vsgraysim::render {

class VulkanFrameSubmission {
public:
    void command(VkCommandBuffer);
    void wait(VkSemaphore,VkPipelineStageFlags);
    void signal(VkSemaphore);
    [[nodiscard]] VkSubmitInfo arguments() const;
    bool empty() const { return commands_.empty(); }

private:
    std::vector<VkCommandBuffer> commands_;
    std::vector<VkSemaphore> waits_,signals_;
    std::vector<VkPipelineStageFlags> stages_;
};

}
