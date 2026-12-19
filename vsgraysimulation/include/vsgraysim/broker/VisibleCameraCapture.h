#pragma once

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace vsgraysim {

struct VisibleCameraCapture {
    // A cap shared by the configuration, broker and worker protocol. A frame
    // with all RGB products enabled fits inside the existing 16 MiB envelope.
    static constexpr uint64_t maxPixels = 512'000;
    std::string profile_id;
    uint32_t profile_revision = 0;
    uint64_t exposure_start_ns = 0;
    uint32_t exposure_samples = 1;
    uint8_t channels = 1;
    uint8_t adc_bits = 0;
    uint16_t black_level_dn = 0;
    float analog_gain = 1;
    float focal_length_mm = 0;
    float focus_distance_m = 0;
    std::vector<uint16_t> raw_dn;  // mono or interleaved camera-channel DN
    std::vector<uint8_t> srgb;     // interleaved sRGB from the camera ISP
    std::vector<float> aperture_rgb; // interleaved P0 sub-band radiance, single-sample captures only

    bool valid(uint8_t stage, uint64_t pixels, uint64_t endNs) const {
        if (!pixels || pixels > maxPixels || profile_id.empty() || profile_id.size() > 80 ||
            !profile_revision || exposure_start_ns >= endNs || exposure_samples < 1 || exposure_samples > 8 ||
            (channels != 1 && channels != 3) || adc_bits < 4 || adc_bits > 16 ||
            black_level_dn >= (1u << adc_bits)-1u || !std::isfinite(analog_gain) || analog_gain <= 0 ||
            !std::isfinite(focal_length_mm) || focal_length_mm <= 0 ||
            !std::isfinite(focus_distance_m) || focus_distance_m < 0)
            return false;
        if (stage != 0 && stage != 2 && stage != 3 && stage != 4) return false;
        if ((stage == 3 || !raw_dn.empty()) &&
            ((stage != 3 && stage != 4) || raw_dn.size() != pixels*channels))
            return false;
        if (srgb.size() != (stage == 4 && channels == 3 ? pixels*3 : 0)) return false;
        return aperture_rgb.empty() ||
            (stage != 0 && exposure_samples == 1 && aperture_rgb.size() == pixels*3);
    }
};

} // namespace vsgraysim
