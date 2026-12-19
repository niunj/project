#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace vsgraysim::render {

enum class NativeVoxelOverlaySpace : uint32_t {
    Scene,  // scene-chart metres, with reverse-depth occlusion
    Pixels  // physical pixels from the top-left corner, with no depth test
};

struct NativeVoxelOverlayLine {
    std::array<float,3> from{}, to{};
    std::array<float,4> color{1.f,1.f,1.f,1.f}; // display-linear sRGB and straight alpha
    float widthPixels=1.f;
    NativeVoxelOverlaySpace space=NativeVoxelOverlaySpace::Scene;
    bool operator==(const NativeVoxelOverlayLine&) const=default;
};

inline constexpr std::size_t maxNativeVoxelOverlayLines=8192;

}
