#pragma once
#include <vulkan/vulkan.h>
#include <functional>
#include <span>
#include <string_view>

namespace vsgraysim::render::detail {

// Owned by VulkanDevice. Borrowed devices remain valid uncached callers.
void openPipelineCache(VkDevice,VkPhysicalDevice) noexcept;
VkPipelineCache pipelineCache(VkDevice);
// Keep expensive builds across abrupt host shutdowns. Called at a joined batch boundary.
void checkpointPipelineCache(VkDevice) noexcept;
void closePipelineCache(VkDevice) noexcept;

struct PipelineBuild {
    std::string_view name;
    std::function<void()> compile;
};
// Jobs write disjoint destinations. All jobs finish before shared shader
// modules, layouts or render passes can be released, even on an exception.
void buildPipelines(std::span<const PipelineBuild> jobs);
}
