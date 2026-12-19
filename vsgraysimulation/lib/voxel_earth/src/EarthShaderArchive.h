#pragma once

#include <vulkan/vulkan.h>
#include <cstdint>
#include <span>
#include <string_view>

namespace vsgraysim::earth {

struct EarthShaderCode {
    VkShaderStageFlagBits stage;
    std::span<const uint32_t> words;
    bool sceneLinear;
};

// Generated from the same source for native Vulkan and compatibility draws.
EarthShaderCode earthShaderCode(std::string_view name);

}
