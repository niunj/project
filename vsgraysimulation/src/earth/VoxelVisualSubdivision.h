#pragma once

#include <array>
#include <bit>
#include <cstdint>
#include <limits>

namespace vsgraysim::earth::detail {

inline constexpr uint32_t maximumVisualVoxelSubdivision = 8;

inline bool validVisualVoxelSubdivision(uint32_t subdivision) {
    return subdivision <= maximumVisualVoxelSubdivision && std::has_single_bit(subdivision);
}

inline bool supportsVisualVoxelSubdivision(const std::array<int,3>& dimensions, uint32_t subdivision) {
    // Keep the display grid representable in native solid archives and the
    // fitted-cell table's 32-bit keys before allocating its brick directory.
    constexpr uint64_t maximumAxisCells = 16384, maximumBrickCount = 1'000'000;
    constexpr uint64_t brickSide = 8;
    uint64_t cells = 1, bricks = 1;
    for (const auto axis : dimensions) {
        if (axis <= 0) return false;
        const auto side = uint64_t(axis) * subdivision;
        if (side == 0 || side > maximumAxisCells) return false;
        cells *= side;
        bricks *= (side + brickSide - 1) / brickSide;
    }
    return cells <= std::numeric_limits<uint32_t>::max() && bricks <= maximumBrickCount;
}

}
