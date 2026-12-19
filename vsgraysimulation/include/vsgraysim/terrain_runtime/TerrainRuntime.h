#pragma once
#include <cstdint>
#include <span>

namespace vsgraysim::terrain {
// Presentation data only. Never pass height, occupancy or spectral samples.
void resolveOrthoDetail(std::span<uint8_t> srgbRgba, uint32_t width, uint32_t height);
enum class CoverKind { Surface, Clearance };
// Filter a cold-start page without averaging away narrow exclusion strips.
void reduceMaterial(std::span<const uint8_t> rgba, uint32_t width, uint32_t height,
                    std::span<uint8_t> output, uint32_t scale, CoverKind kind);
}
