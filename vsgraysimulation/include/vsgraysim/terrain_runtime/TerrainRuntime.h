#pragma once
#include <cstdint>
#include <span>
#include <array>

namespace vsgraysim::terrain {
// One immutable bilinear support cell in a visual cover atlas. Heights
// are metres, slopes m/m and mixed height derivative 1/m. The mixed term
// describes a bilinear patch, not mean curvature of the surveyed DTM.
struct CoverSupport {
    std::array<float,4> y;
    std::array<float,2> eastRise,northRise;
    float height(float u,float v) const;
    std::array<float,2> gradient(float u,float v,float dx,float dz) const;
    float mixedDerivative(float dx,float dz) const;
};
CoverSupport coverSupport(std::span<const uint8_t> rgba,uint32_t width,uint32_t height,
                          uint32_t x,uint32_t z,std::array<float,2> rangeM);

// Presentation data only. Never pass height, occupancy or spectral samples.
void resolveOrthoDetail(std::span<uint8_t> srgbRgba, uint32_t width, uint32_t height);
enum class CoverKind { Surface, Clearance, LinearCoverage };
// Filter a cold-start page without averaging away narrow exclusion strips.
void reduceMaterial(std::span<const uint8_t> rgba, uint32_t width, uint32_t height,
                    std::span<uint8_t> output, uint32_t scale, CoverKind kind);
}
