#pragma once

#include <rocky_env/GpuSensorRuntime.h>
#include <vsgraysim/broker/SensorFrames.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace vsgraysim::earth {

inline void attachVisibleCameraCapture(VisFrame& frame, const rockyenv::sensor::SensorProfile& profile,
                                      const rockyenv::sensor::GpuMeasurementProduct& product) {
    const auto& model = *profile.visibleCamera;
    auto& capture = frame.camera.emplace();
    capture.profile_id = model.profileId;
    capture.profile_revision = model.revision;
    capture.exposure_start_ns = uint64_t(std::llround(product.start_time*1e9));
    capture.exposure_samples = model.exposureSamples;
    capture.channels = model.monochrome ? 1 : 3;
    capture.adc_bits = uint8_t(profile.detector.bits);
    capture.black_level_dn = uint16_t(model.readout.blackLevelDn);
    capture.analog_gain = float(model.readout.analogGain);
    capture.focal_length_mm = float(model.focalLengthMm(profile.width, profile.detector.pixel_pitch_um, profile.fov_deg));
    capture.focus_distance_m = float(model.lens.focusDistanceM);
    frame.gain = capture.analog_gain;
    const auto pixels = frame.intensity.size();
    const auto& raw = frame.stage == 3 ? product.rgba : product.cameraRaw;
    if (!raw.empty()) {
        if (raw.size() != 4*pixels) throw std::runtime_error("invalid camera RAW image shape");
        const auto maxDn = float((1u << capture.adc_bits)-1u);
        capture.raw_dn.resize(pixels*capture.channels);
        for (size_t i = 0; i < pixels; ++i) for (uint8_t c = 0; c < capture.channels; ++c) {
            const float value = raw[4*i+c];
            if (!std::isfinite(value) || value < 0 || value > maxDn || value != std::floor(value))
                throw std::runtime_error("invalid DN in GPU camera readout");
            capture.raw_dn[i*capture.channels+c] = uint16_t(value);
        }
    }
    if (frame.stage == 4 && !model.monochrome) {
        capture.srgb.resize(3*pixels);
        for (size_t i = 0; i < pixels; ++i) for (size_t c = 0; c < 3; ++c) {
            const float value = product.rgba[4*i+c];
            if (!std::isfinite(value)) throw std::runtime_error("invalid GPU camera ISP pixel");
            capture.srgb[3*i+c] = uint8_t(std::lround(255*std::clamp(value,0.f,1.f)));
        }
    }
    if (!product.cameraAperture.empty()) {
        if (product.cameraAperture.size() != 4*pixels) throw std::runtime_error("invalid P0 reference image shape");
        capture.aperture_rgb.resize(3*pixels);
        for (size_t i = 0; i < pixels; ++i)
            std::copy_n(product.cameraAperture.data()+4*i,3,capture.aperture_rgb.data()+3*i);
    }
    if (!capture.valid(frame.stage, pixels, frame.timestamp_ns))
        throw std::runtime_error("invalid visible camera capture metadata");
}

} // namespace vsgraysim::earth
