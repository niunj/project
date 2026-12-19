#pragma once
#include <array>

namespace vsgraysim::nature {
using Spectrum = std::array<float,4>;
struct AtmosphereRuntime {
    // Columns in metres, isotropic multiple-scatter radiance per unit solar irradiance.
    std::array<Spectrum,32*24> columns{};
    std::array<Spectrum,24*16> diffuse{};
    static const AtmosphereRuntime& earth();
    Spectrum upward(float altitudeM,float mu) const;
};
struct SkyConditions {
    Spectrum sun{},moon{}; // chart directions, w unused
    float cloudCover{},overcast{},humidity{},windMps{},rain{},snow{};
    float visibilityExtinction{},precipitationExtinction{},heightScaleM{},eyeHeightM{};
    float baseM{},topM{};
    bool lunar{};
};
struct CloudRuntime {
    // Thermal development, shear, droplet retention, precipitation loading.
    static Spectrum profile(const SkyConditions&);
    static float shellWeight(float planetaryBlend);
    // Moisture and convergence in an advecting regional weather chart.
    // East/north distances in metres. No view or frame-dependent inputs.
    static void organizeBank(Spectrum& centerDensity,Spectrum& radiiReach,const SkyConditions&,
                             std::array<float,2> wind,std::array<double,2> travel,float phase,float weight);
    // Render-only bank. Keep its base, ID and integrated ellipsoid density.
    static void developBank(Spectrum& centerDensity,Spectrum& radiiReach,const Spectrum& shape,
                            float layerTopM,float windMps,float growth);
};
struct VolumetricMediumRuntime {
    // Fraction of residual extinction resolved locally, range, scale height, heterogeneity.
    static Spectrum volume(const SkyConditions&);
};
struct EnvironmentLighting {
    // First angular moment relative to a horizontal receiver. RGB horizon / zenith contrast.
    Spectrum moment{},contrast{};
    static EnvironmentLighting project(const SkyConditions&);
};
struct alignas(16) EnvironmentFrame {
    Spectrum cloud{},medium{};
    EnvironmentLighting lighting{};
    AtmosphereRuntime air;
};
}
