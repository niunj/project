#pragma once
#include <vsgraysim/water_runtime/Propagation.h>

#include <vsgraysim/render/NativeVoxelOverlay.h>
#include <vsgraysim/nature/SurfaceSystems.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vsgraysim::render {

using NativeMatrix = std::array<float,16>;
using NativeVec3 = std::array<float,3>;
struct NativeCloudView;
struct PublishedCloudVolume;

struct NativeSurfaceVertex {
    NativeVec3 position, normal;
    std::array<float,2> uv;
};

struct NativeGeometryPage {
    std::vector<NativeSurfaceVertex> vertices;
    std::vector<uint32_t> indices;
    std::array<float,4> sphere{0,0,0,-1};
};

enum class NativeTextureEncoding : uint32_t { Srgb, Linear, Rgb9e5 };

struct NativeTexturePage {
    uint32_t width = 0, height = 0;
    std::vector<uint8_t> rgba;
    NativeTextureEncoding encoding = NativeTextureEncoding::Srgb;
    uint32_t maximumMipLevels = 0; // zero selects the device-supported chain
};

// Publish immutable texels and calculate their content key on the producer
// thread, before a viewport first needs the page.
std::shared_ptr<const NativeTexturePage> publishNativeTexturePage(NativeTexturePage page);

struct NativeSurfaceLod {
    uint32_t geometry = UINT32_MAX;
    float geometricErrorM = 0.f;
};

struct NativeSurfaceDraw {
    std::string object;
    uint32_t geometry = 0;
    uint32_t texture = UINT32_MAX;
    NativeMatrix pose{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    std::array<float,4> tint{1,1,1,1};
    uint32_t normalTexture = UINT32_MAX, surfaceTexture = UINT32_MAX, emissiveTexture = UINT32_MAX;
    // AO, perceptual roughness, metalness and alpha cutoff. With an ORM
    // map the first three components are channel multipliers.
    std::array<float,4> surface{1,.55f,0,0};
    std::array<NativeSurfaceLod,2> lod{};
    bool transparent = false;
    float glassThicknessM = 0.f, glassAttenuationDistanceM = 0.f;
    NativeVec3 glassAttenuationColor{1,1,1};
    bool terrain = false;
    uint32_t groundMaterialDetail = 0; // transient terrain imagery material profile
    // A streamed ground clearance page replaces the terrain normal map or
    // the vegetation ORM slot for these procedural draws.
    bool groundBoundary = false;
    // Transient atlas transform for a terrain vegetation draw. The normal
    // slot supplies linear ground height, cover and canopy height instead.
    std::optional<std::array<float,4>> vegetationUv;
    // Presentation only, never serialized into simulation or occupancy.
    enum class Detail : uint8_t { None, Wood, Stone, Understory, FacadeRelief };
    Detail detail=Detail::None;
    // Bark/leaf chart, relative transmission and bending. Visual only.
    std::array<float,4> woodyProfile{0,4,1,1};
};

// Solid payload in object-local coordinates. A contour plane is measured
// from the cell centre. Color contains sRGB RGB and linear coverage.
struct NativeSolidCell {
    enum : uint32_t { Occupied=1, Contour=2, Glass=4, Thin=8, AuthoredTransmission=32, ColorPatch=64, HeightPatch=128 };
    static constexpr uint32_t colorPatchAxisMask=3u, colorPatchFine=4u;
    // HeightPatch is a display-only bilinear roof over an occupied column.
    // plane=h00 in [0,1], normal/shadingNormal low 16 bits=h10/h01,
    // bits 16..23 each contain the low/high byte of h11 (all UNORM16).
    // High bytes retain the colour chart and material flags.
    uint32_t rgba=0;
    uint32_t normal=0; // Signed geometric normal XYZ, plus glass transmission or color chart metadata.
    uint32_t surface=0;
    float plane=0.f;
    uint32_t shadingNormal=0; // Signed normal XYZ and inverse dielectric specular strength in the high byte.
    uint32_t emission=0; // Linear RGB9E5, or one-based first 4x4 tile of a color patch.
    bool operator==(const NativeSolidCell&) const=default;
};

// GPU-only surface coverage in the two axes perpendicular to projectionAxis
// (ascending XYZ order). Bounds are minU, minV, maxU, maxV as UNORM8.
// A zero mask leaves the base cell's analytical contour unchanged.
// Continuation stores eight certified intervals per horizontal edge, ordered
// -X, +X, -Z, +Z. It is zero for contours without continuation.
struct NativeSolidDisplayPatch {
    std::array<uint32_t,2> mask{};
    uint32_t bounds=0, continuation=0, firstLayer=0, projectionAndCount=0;
    uint32_t projectionAxis() const {return projectionAndCount&3u;}
    uint32_t layerCount() const {return projectionAndCount>>2u;}
};

struct NativeSolidPage {
    static constexpr uint32_t edge=8;
    static constexpr uint32_t cellCount=edge*edge*edge, maximumExtraLayers=3;
    static constexpr uint32_t maximumDisplayCells=cellCount*(1+2*maximumExtraLayers);
    using Cells=std::array<NativeSolidCell,cellCount>;
    Cells cells{};
    // Optional render payload. First one patch record per base cell, then
    // paired material cell and patch records for each extra layer. It uses
    // the same GPU pool as base cells without growing the terrain cell stride.
    std::vector<NativeSolidCell> displayCells;
};

struct NativeSolidInstance {
    std::string object;
    NativeVec3 origin{};
    std::array<uint32_t,3> dimensions{};
    float cellSize=0.f;
    NativeMatrix pose{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    // X-major page directory. Null entries describe empty bricks.
    std::vector<std::shared_ptr<const NativeSolidPage>> pages;
    bool terrain=false,glass=false;
    // Optional display color. Fine charts occupy four consecutive aligned 4x4 tiles.
    static constexpr size_t texelsPerTile=16,maximumSurfaceTiles=1'048'576;
    std::shared_ptr<const std::vector<uint32_t>> surfaceTexels;
};

struct NativeSceneWeather {
    std::array<int32_t,3> utcDate{2026,9,10};
    double utcHours = 4.;
    float cloudCover = .25f, rainMmHour = 0.f, snowMmHour = 0.f, humidity = .55f;
    float windSpeedMps = 4.f, windAzimuthDegrees = 70.f;
    float visibilityM = 40000.f, cloudBaseM = 1400.f, cloudTopM = 3200.f;
    float surfaceWetness = 0.f, snowCover = 0.f, fogHeightM = 450.f, overcast = 0.f;
    float lightningActivity = 0.f;
};

struct NativeOceanWave {
    float amplitudeM=0, waveNumber=0, east=1, south=0;
    double angularFrequency=0, phase=0;
};

using NativeOceanWake=water::Wake;
using NativeOceanFoam=water::Foam;

struct NativeSceneOcean {
    static constexpr size_t maximumWaves=16;
    static constexpr size_t maximumWakes=24,maximumFoam=192;
    float meanHeightM=0, bottomM=-40, halfExtentM=4096;
    float inverseEastRadius=0, inverseNorthRadius=0;
    std::array<float,2> meanSlope{};
    float windSpeedMps=0, windAzimuthDegrees=0;
    NativeVec3 absorption{}, scattering{}; // inverse metres
    std::vector<NativeOceanWave> waves;
    std::array<float,2> currentMps{};
    std::vector<NativeOceanWake> wakes;
    std::vector<NativeOceanFoam> foam;
    std::vector<water::Hull> hulls; // transient live waterline inputs, not persisted
};

// Immutable presentation data, in a local chart measured in metres. Surface
// pages are derived from an already-published world, including any fractures.
struct NativeEarthDemand;
// Transient display transport in the same local metre chart as the scene.
// For a wall axis.xyz is its outward normal and axis.w its half height.
// For a crown axis.xyz contains the ellipsoid radii and axis.w is negative.
struct NativeRadiancePatch {
    std::array<float,4> centreRadius;
    std::array<float,4> axis;
    std::array<float,4> albedoOpacity;
};
struct NativeVoxelScene {
    uint64_t revision = 0, contentRevision = 0, tick = 0;
    double timeSeconds = 0.;
    std::array<double,4> anchor{}; // geodetic latitude, longitude, height, heading
    NativeSceneWeather weather;
    std::optional<NativeSceneOcean> ocean;
    std::vector<std::shared_ptr<const NativeGeometryPage>> geometry;
    std::vector<std::shared_ptr<const NativeTexturePage>> textures;
    std::vector<NativeSurfaceDraw> draws;
    std::vector<NativeSolidInstance> solids;
    // Transient view-dependent composition with surveyed sea imagery.
    float localOceanCoverage=1.f;
    // Transient GPU request mailbox. Not part of snapshot identity or archives.
    std::shared_ptr<NativeEarthDemand> earthDemand;
    // Ordered promotion candidates for interactive ortho streaming only.
    // The fallback covers the same UV domain. UINT32_MAX is a prefetch-only
    // page. Never serialized or included in the scene content hash.
    struct OrthoCover {uint32_t index;std::shared_ptr<const NativeTexturePage> page;};
    std::vector<OrthoCover> orthoCovers;
    // Generated with display LODs. Never archived or used by physics.
    std::vector<NativeRadiancePatch> radiancePatches;
};

enum class NativeVoxelLayer : uint32_t {
    Combined, Direct, Indirect, Specular, Transmission, Emissive, BaseColor, SurfaceNormal, RoughnessMetallic,
    Roughness=9, Metalness, Occlusion, CameraNormal, CameraGeometricNormal
};

// Distance is expressed as a fraction of the chosen instance's local bounds.
// An empty object selects the first solid object other than terrain, if present.
struct NativeVoxelSection {
    std::string object;
    uint32_t axis=0;
    float position=.5f;
    bool reverse=false;
    // Diagnostic cut through grid occupancy, including unshaded interior
    // cells. Publish the selected object at physical pitch for measurements.
    bool occupancy=false;
    bool operator==(const NativeVoxelSection&) const=default;
};

const NativeSolidInstance* nativeSectionTarget(const NativeVoxelScene&,const NativeVoxelSection&);
std::array<float,4> nativeSectionPlane(const NativeSolidInstance&,const NativeVoxelSection&);

struct NativeVoxelPointLight {
    NativeVec3 position{};
    NativeVec3 intensity{}; // linear RGB radiant intensity
    float radiusM=.08f, rangeM=25.f;
};

struct NativeLightningFlash {
    NativeVec3 lower{},upper{};
    float radiance=0.f;
    uint32_t seed=0;
};

struct NativePlanetaryCloud {
    float cover=0.f,baseM=1400.f,topM=3200.f;
    std::array<float,2> advectionRadians{};
};

struct NativeWaterAppearance {
    static constexpr uint32_t gridSize=64;
    std::array<double,4> anchor{};
    std::array<float,4> boundsXZ{}; // west, north, east, south in the scene chart
    float reflectanceRange=.08f;
    std::array<uint32_t,gridSize*gridSize> texels{}; // premultiplied water reflectance RGB and coverage, RGBA8
};

// Moon-fixed axes in local chart coordinates; a zero pole denotes an
// authored view without an astronomical surface frame.
struct NativeLunarSurfaceFrame {
    NativeVec3 primeMeridian{}, northPole{};
    float moonToSunRangeRatio=0.f; // observer-to-Moon / observer-to-Sun
};

struct NativeVoxelView {
    static constexpr size_t maxPointLights=8;
    NativeMatrix viewProjection{};
    NativeVec3 sunDirection{.48f,.79f,-.38f};
    NativeVec3 sunlight{1.f,.94f,.83f};
    std::optional<NativeVec3> sunlightBeforeClouds;
    std::optional<NativeVec3> moonlightBeforeAir;
    NativeVec3 skyLight{.27f,.33f,.46f};
    std::optional<std::array<NativeVec3,2>> surfaceSky; // below-deck and clear daylight at unit air density
    NativeVec3 eye{};
    float exposure = 1.f;
    NativeVoxelLayer layer = NativeVoxelLayer::Combined;
    float geometricErrorPixels = 1.f;
    NativeVec3 skyHorizon{}, skyZenith{}, fogColor{}, moonDirection{}, moonlight{};
    float fogExtinction = 0.f, fogHeightM = 450.f, moonPhase = 0.f;
    float sunAngularRadius = .00465f, moonAngularRadius = .00452f;
    float lunarDiscRadianceScale = .19f; // multichannel albedo atlas to scene radiance
    NativeLunarSurfaceFrame lunarSurface;
    double greenwichSiderealRadians = 0.;
    float solarIrradianceScale=1.f,planetaryBlend=0.f;
    NativePlanetaryCloud planetaryCloud;
    float aerosolDensity = 1.f, skyCloudTransmission = 1.f;
    float lunarCloudTransmission = 1.f; // fraction already applied to moonlight at the ground
    float diffuseDeckCoverage = 0.f; // regional daylight fraction supplied by the overcast sky
    std::array<float,2> regionalCloudDeck{};
    // Fade optical bottom samples before the edge of an estimated coastal
    // floor. Zero selects the normal bathymetry and open-ocean shading.
    float estimatedShoreFloorCutoffM = 0.f;
    // Extend a curved sea to the visual horizon without enlarging the
    // local simulated water body or its disturbance fields.
    float minimumOceanRenderHalfExtentM = 0.f;
    std::shared_ptr<const NativeWaterAppearance> waterAppearance;
    std::optional<std::array<double,2>> precipitationWindTravelXZ; // chart metres at scene time
    bool skyParametersValid = false;
    bool traceSolidVoxels = true;
    std::shared_ptr<const NativeCloudView> clouds;
    std::shared_ptr<const PublishedCloudVolume> publishedCloud;
    std::optional<NativeVoxelSection> section;
    // Zero selects the renderer's device-local page budget. A selected
    // section and solids without a surface fallback are mandatory.
    uint64_t solidPageBudgetBytes = 0;
    // Interactive deadline for optional page promotions. Zero keeps reference
    // captures independent of GPU load and of the preceding frame timing.
    float frameBudgetMs = 0.f;
    uint8_t resourcePriority=1; // 0 preview, 1 normal, 2 foreground, 3 independent
    // Dual-published models can use their derived surface below this
    // projected cell size. Zero keeps the normal solid budget policy.
    float minimumSolidCellPixels = 0.f;
    std::vector<NativeVoxelPointLight> pointLights;
    NativeLightningFlash lightning;
    std::vector<std::array<float,16>> exhaustMedia; // at most sixteen scene-clock optical volumes
    std::vector<NativeVoxelOverlayLine> overlayLines;
    // The linear instance walk remains available for numerical validation.
    bool accelerateSolidInstances = true;
    nature::Profile nature;
    std::vector<water::Zone> waterZones;
    // Layer isolation for capture. The wave and particle clocks keep advancing.
    bool showBreakerVolume = true;
};

NativeMatrix multiplyNativeMatrices(const NativeMatrix&,const NativeMatrix&);
NativeVoxelView nativePerspectiveView(NativeVec3 eye,NativeVec3 target,float fovyRadians,
                                     float aspect,float nearDepth,float farDepth);
NativeVoxelView nativePerspectiveView(NativeVec3 eye,NativeVec3 target,NativeVec3 up,float fovyRadians,
                                     float aspect,float nearDepth,float farDepth);
std::array<float,4> nativePageSphere(const NativeGeometryPage&);
uint32_t selectNativeGeometry(const NativeVoxelScene&,const NativeSurfaceDraw&,const NativeVoxelView&,uint32_t heightPixels);
void validateNativeGeometryPage(const NativeGeometryPage&);
void validateNativeTexturePage(const NativeTexturePage&);
// Retained consumers may validate pages once and then check only the scene's
// references and frame data. Archive readers always validate both.
void validateNativeVoxelScene(const NativeVoxelScene&,bool validatePagePayloads=true);
void writeNativeVoxelScene(const std::filesystem::path&,const NativeVoxelScene&);
NativeVoxelScene readNativeVoxelScene(const std::filesystem::path&);

}
