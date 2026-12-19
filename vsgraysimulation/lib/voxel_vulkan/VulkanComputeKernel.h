#pragma once
#include <vulkan/vulkan.h>
#include <span>
namespace vsgraysim::render {
// Pipeline belongs to the caller. The device cache is shared by graphics,
// sensor command recorders and headless compute workloads.
VkPipeline createComputeKernel(VkDevice,VkPipelineLayout,std::span<const uint32_t> code);
}
