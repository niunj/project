#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>
#include <optional>
#include <vector>

namespace vsgraysim::render {

struct NativeCelestialFrame {
    // Geocentric mean equator and equinox of date. UTC approximates UT1.
    double greenwichSiderealRadians=0.;
    std::array<double,3> sunEcefM{},moonEcefM{};
    double solarIrradianceScale=1.;
    double daysSinceJ2000=0.;

    std::array<double,3> toEarthFixed(const std::array<double,3>& meanEquatorial) const;
    std::array<double,3> toMeanEquatorial(const std::array<double,3>& earthFixed) const;
};

NativeCelestialFrame nativeCelestialFrame(const std::array<int,3>& utcDate,double utcHours);

// Additional visual decks use altitude above mean sea level in the weather chart.
struct NativeCloudLayer {
    float baseM, topM, cover;
};

struct NativeEnvironmentInput {
    std::array<double,4> anchor{}; // WGS84 latitude, longitude, height and heading
    std::array<int,3> utcDate{2026,9,10};
    double utcHours = 4.;   // absolute hour for this scene snapshot, not elapsed time
    double timeSeconds = 0.;
    float exposure = 1.f;
    float cloudCover = .25f, precipitation = 0.f, humidity = .55f;
    float windSpeedMps = 4.f, windAzimuthDegrees = 70.f;
    float aerosolTurbidity = 1.f;
    float visibilityM = 40000.f, fogHeightM = 450.f, overcast = 0.f;
    float snowCover = 0.f;
    float cloudBaseM = 1400.f, cloudTopM = 3200.f;
    bool drawClouds=true, authoredOvercast=true;
    bool hasPublishedCloud=false;
    bool planetaryContext=false;
    std::optional<float> surfaceWetness;
    std::optional<float> observerHeightM;
    std::optional<std::array<double,2>> windTravelEastNorthM;
    float lightningActivity=0.f;
    float rainMmHour=0.f,snowMmHour=0.f;
    std::vector<NativeCloudLayer> additionalCloudLayers;
};

struct NativeEnvironmentState {
    NativeVec3 sunDirection{}, moonDirection{}, sunlight{}, moonlight{}, skyLight{};
    NativeVec3 sunlightBeforeClouds{};
    std::optional<std::array<NativeVec3,2>> surfaceSky; // below-deck and clear daylight at unit air density
    NativeVec3 moonlightBeforeAir{}; // phase- and distance-weighted irradiance outside the atmosphere
    NativeVec3 horizonColor{}, zenithColor{}, fogColor{}, windVelocityMps{};
    std::array<double,3> windTravelM{};
    double greenwichSiderealRadians = 0.;
    float solarIrradianceScale=1.f,planetaryBlend=0.f;
    NativePlanetaryCloud planetaryCloud;
    float sunElevationDegrees = 0.f, moonElevationDegrees = 0.f, moonPhase = 0.f;
    float sunAngularRadius = 0.f, moonAngularRadius = 0.f;
    float lunarDiscRadianceScale = .19f;
    NativeLunarSurfaceFrame lunarSurface;
    float aerosolDensity = 1.f, skyCloudTransmission = 1.f;
    float lunarCloudTransmission = 1.f; // regional deck, incident moonlight to ground
    float diffuseDeckCoverage = 0.f;
    std::array<float,2> regionalCloudDeck{}; // closed-sky fraction and vertical optical depth
    float exposure = 1.f, fogExtinction = 0.f, fogHeightM = 450.f; // inverse metres, metres
    float surfaceWetness = 0.f, snowCover = 0.f;
    float significantWaveHeightM = 0.f, peakWavePeriodSeconds = 0.f;
    float dominantWaveLengthM = 0.f, waterRoughness = .04f;
    std::shared_ptr<const NativeCloudView> clouds;
    NativeLightningFlash lightning;
};

// Pure UTC and authored-weather evaluation, including the standalone sky
// gradient. Live viewers can use their sampled sky radiance in its place.
NativeEnvironmentState evaluateNativeEnvironment(const NativeEnvironmentInput&);
NativeEnvironmentInput nativeEnvironmentInput(const NativeVoxelScene&,float exposure=1.f);
// Rain and snow extinction at ground level, then the lower and upper
// limits of the fade into the cloud layer, in metres.
std::array<float,4> nativePrecipitationOptics(float visibilityExtinction,float rainMmHour,float snowMmHour,
                                              float cloudBaseM,float cloudTopM);
void applyNativeEnvironment(NativeVoxelView&,const NativeEnvironmentState&);
const NativeTexturePage& nativeStarAtlas();
const NativeTexturePage& nativeMoonAtlas();

}
