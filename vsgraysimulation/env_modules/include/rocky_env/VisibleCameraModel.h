#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <string>

namespace rockyenv::sensor {

// Camera configuration starts at the aperture. Weather, illumination and
// surface materials belong to the provider of the incident radiance.
struct VisibleCameraModel {
    std::string profileId;
    uint32_t revision = 1;
    uint32_t exposureSamples = 1;
    bool monochrome = false;
    bool recordRaw = false;
    bool recordAperture = false;

    struct Lens {
        std::array<double, 2> principalOffsetPx{};
        std::array<double, 4> distortion{}; // k1, k2, p1, p2 in normalized camera coordinates
        double edgePsfSigmaPx = 0;
        bool diffraction = false;
        double temperatureK = 293.15;
        double emissivity = 0; // Effective in-band emission reaching the pupil.
        double focusDistanceM = 0; // 0 denotes infinity when defocus is enabled
        bool thinLensDefocus = false;
    } lens;

    struct Readout {
        double analogGain = 1;
        uint32_t blackLevelDn = 0;
        double darkElectronsPerSecond = 0;
        double photoResponseStdDev = 0;
        double darkOffsetStdDevElectrons = 0;
        double defectivePixelFraction = 0;
        uint32_t fixedPatternSeed = 1;
        std::array<double, 3> quantumEfficiency{0.62, 0.62, 0.62};
    } readout;

    struct Isp {
        // Optional preview controls, disabled for existing calibrated products.
        bool gpuPercentileWindow = false;
        double histogramContrast = 0; // [0,1] global CDF blend, display only, no spatial sharpening
        // Two detector readouts of the same frozen focal exposure. Not a model
        // of sequential exposures/motion; both ADC products remain available.
        double dualExposureRatio = 1;
        std::array<double, 3> whiteBalance{1, 1, 1};
        std::array<double, 9> colorMatrix{1, 0, 0, 0, 1, 0, 0, 0, 1};
        double displayGain = 1;
        double logStrength = 0; // Display-only log compression; zero preserves linear mapping.
        double windowLow = 0, windowHigh = 1; // Linear normalized detector signal, before display encoding.
    } isp;

    static double focalLengthMm(uint32_t width, double pitchUm, double horizontalFovDeg) {
        return width * pitchUm * .0005 / std::tan(horizontalFovDeg * 0.008726646259971648);
    }
};

} // namespace rockyenv::sensor
