#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace vsgraysim {

// Apply one exposure to all three scene-linear channels. The preview never
// replaces the radiometric product, and Qt and the service use the same mapping.
inline std::vector<uint8_t> visibleRgbPreview(const std::vector<float>& rgb,
    uint32_t width, uint32_t height, uint32_t stride = 1)
{
    if (!width || !height || !stride || rgb.size() != uint64_t(width)*height*3)
        return {};

    const auto pixels = rgb.size() / 3;
    const auto sampleStride = std::max<size_t>(1, (pixels + 4095) / 4096);
    std::vector<float> peaks;
    peaks.reserve(4096);
    auto positive = [](float value) { return std::isfinite(value) ? std::max(value, 0.f) : 0.f; };
    for (size_t i = 0; i < pixels; i += sampleStride) {
        const auto* p = rgb.data() + 3*i;
        peaks.push_back(std::max({positive(p[0]), positive(p[1]), positive(p[2])}));
    }
    const auto percentile = peaks.begin() + (peaks.size() - 1)*99/100;
    std::nth_element(peaks.begin(), percentile, peaks.end());
    const float white = std::max(*percentile, 1e-9f);

    std::vector<uint8_t> result;
    result.reserve(size_t(1+(width-1)/stride) * (1+(height-1)/stride) * 3);
    for (uint64_t y = 0; y < height; y += stride) {
        for (uint64_t x = 0; x < width; x += stride) {
            const auto* p = rgb.data() + 3*(y*width + x);
            for (int c = 0; c < 3; ++c) {
                const float linear = std::min(positive(p[c])/white, 1.f);
                const float code = linear <= .0031308f
                    ? 12.92f*linear : 1.055f*std::pow(linear, 1.f/2.4f)-.055f;
                result.push_back(uint8_t(std::lround(255*code)));
            }
        }
    }
    return result;
}

} // namespace vsgraysim
