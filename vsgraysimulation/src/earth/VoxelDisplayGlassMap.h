#pragma once

#include "NativeModelBake.h"
#include <glm/glm.hpp>

namespace vsgraysim::earth::detail {

class VoxelDisplayGlassMap {
public:
    explicit VoxelDisplayGlassMap(const VoxelDisplayGlassConfig& config);
    bool covers(glm::vec2 uv) const;

    int width = 0;
    int height = 0;
    float transmission = 0.f;
    float roughness = 0.f;

private:
    std::vector<uint8_t> glass_;
};

}
