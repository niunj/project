#ifndef NATIVE_VOXEL_GLSL
#define NATIVE_VOXEL_GLSL

#include "native_voxel_cloud_types.glsl"
#include "native_voxel_ocean_types.glsl"

struct NativeVoxelDraw {
    mat4 previousClip;
    vec4 tint;
    vec4 surface;
    uvec4 flags;
    vec4 glass;
    vec4 glassOptics;
    vec4 diffuse[6];
    vec4 reflection[6];
    uvec4 transport[6];
    vec4 vegetationUv;
    mat4 pose;
};

const uint nativeGroundBoundaryFlag=512u;
const uint nativeGrassBladeMode=11u;

vec3 nativeGroundClearance(vec3 encoded) {
    // Signed metres from walls, pavement and reconstructed walls.
    return encoded*2.4-.8;
}

vec2 nativeGroundAtlasUv(vec2 imageUv,vec2 atlasSize) {
    return (imageUv*(atlasSize-2.0)+1.0)/atlasSize;
}

struct NativeSurfacePointLight {
    vec4 positionRadius;
    vec4 intensityRange;
};

const int nativeGgxDfgSize=16;

layout(std430,set=0,binding=0) readonly buffer NativeVoxelFrame {
    mat4 lightClip[4];
    mat4 inverseClip;
    mat4 cameraClip;
    vec4 shadowEnds;
    vec4 sunDirection;
    vec4 sunRadiance;
    vec4 skyRadiance;
    vec4 eye;
    vec4 metrics;
    uvec4 options;
    vec4 horizon;
    vec4 zenith;
    vec4 fog;
    vec4 moonDirection; // xyz direction, w converts ground moonlight to incident light above clouds
    vec4 moonRadiance;
    vec4 atmosphere;
    vec4 planetCentre;
    vec4 planetAxis;
    vec4 cloudOrigin;
    vec4 cloudEast;
    vec4 cloudUp; // xyz chart up, w upper bound of the deep solar column (m)
    vec4 cloudNorth;
    vec4 cloudShadowWindow;
    vec4 cloudSun;
    NativeCloudObject clouds[NATIVE_CLOUD_CAPACITY];
    NativeOceanParameters ocean;
    NativeOceanDisturbance oceanDisturbance;
    vec4 stellarX;
    vec4 stellarY;
    uint shadowPageTable[576];
    mat4 cloudHistoryClip;
    vec4 cloudHistoryShift[NATIVE_CLOUD_CAPACITY];
    uvec4 cloudHistorySampling;
    uint cloudLightBlockers[NATIVE_CLOUD_CAPACITY];
    vec4 precipitation;       // rain and snow water equivalent mm/h, clock, overcast fraction
    vec4 precipitationWind;   // chart x/z wind metres/second, cloud base/top metres
    vec4 precipitationOptics; // rain/snow extinction per metre, vertical fade limits in metres
    vec4 precipitationTravel; // xy hold integrated wind travel in the render chart
    vec4 lightningLower;      // discharge lower endpoint and current pulse strength
    vec4 lightningUpper;      // upper endpoint and 24-bit path seed
    vec4 celestial;           // solar distance factor, planetary blend, sidereal cosine/sine
    vec4 planetaryCloud;      // cover, base/top ellipsoidal heights, shell weight
    vec4 planetaryCloudAdvection; // cos/sin of inverse zonal and meridional rotation
    uvec4 pointLightInfo;      // x contains the visible point light count
    NativeSurfacePointLight pointLights[8];
    vec4 waterAppearanceChart;
    vec4 waterAppearanceOptics;
    uint waterAppearance[4096];
    vec4 regionalDeck;         // closure, zenith optical depth, primary cover, advected front phase
    vec4 grassWind;            // chart bending response and two wrapped phases
    vec4 previousGrassWind;
    vec4 grassBasis,previousGrassBasis; // horizontal direction and bending strength
    uvec2 cloudScreenColumns[32];
    uvec2 cloudScreenRows[18];
    vec4 moonIncident;         // direct lunar irradiance at the top of atmosphere
    vec4 lunarPrime;           // Moon-fixed +X in the scene chart; w = observer range ratio
    vec4 lunarPole;            // Moon-fixed north pole in the same chart
    vec4 exhaustInfo;
    vec4 exhaustMedia[64];
    vec4 surfaceSky[2];       // unit-density regional diffuse daylight below/above cloud, w enables receiver evaluation
    vec4 groundResponse;    // height contrast, relief, wet margin, wetness
    vec4 plantResponse;     // transmission, shelter, snow weight, gust phase
    vec4 waterResponse;     // suspended extinction, breakers, caustics, capillary response
    vec4 flowResponse;      // water velocity in chart m/s, two ripple phases
    uvec4 surfaceCounts;
    vec4 surfaceOrigin;
    vec4 waterHull[16];
    vec4 waterTrail[192];
    vec4 waterSpray[160];
    uint waterCells[25600];
    // x: water zones, y/z: ground/ocean sampling (0 reference, 1..3 live),
    // w: low byte solid sampling, next byte cloud reconstruction tier.
    uvec4 waterCounts;
    vec4 waterZones[512];
    vec4 cloudPhysics, mediumProfile, skyMoment, skyContrast;
    NativeVoxelDraw draws[];
} voxelFrame;

vec3 nativeUnit(vec3 v, vec3 fallback) {
    float lengthSquared = dot(v,v);
    return lengthSquared > 1.e-16 ? v * inversesqrt(lengthSquared) : fallback;
}

// Preserve the camera-space diagnostic convention for both surface paths.
// The projection flips Y for Vulkan. Positive view Z points toward the eye.
vec3 nativeCameraNormal(vec3 n) {
    mat4 rows=transpose(voxelFrame.cameraClip);
    vec3 right=normalize(rows[0].xyz);
    vec3 up=-normalize(rows[1].xyz);
    vec3 back=-normalize(rows[3].xyz);
    return .5+.5*vec3(dot(right,n),dot(up,n),dot(back,n));
}

// The two representations use complementary coverage. One pixel can
// never see the full canopy and its baked counterpart simultaneously.
// Keep the same opacity footprint for the leaf and its shadow. Blend
// toward the area mip at distance instead of exaggerating high frequencies.
float nativeLeafMipBias(float profile) {
    return profile==-3.?-.20:profile==-4.?.18:profile==-5.?-.32:profile< -1.5?-.09:0.;
}
// Convert average slice alpha to optical depth before combining unresolved
// layers. The same stand opening and needle profile drive mask and shadow.
float nativeCrownCoverage(float alpha,float pitch,NativeVoxelDraw draw) {
    float openSky=clamp(draw.surface.x,0.,1.);
    float needle=draw.vegetationUv.z<.45?1.:0.;
    float layers=1.+(.29+.46*(1.-openSky)+.15*needle)*smoothstep(.017,.19,pitch);
    return 1.-pow(clamp(1.-alpha,0.,1.),layers);
}
bool nativeCrownDiscard(NativeVoxelDraw draw,vec2 pixel) {
    if((draw.flags.w&4096u)==0u||draw.vegetationUv.x>=0.)return false;
    // Filaments retreat into the basal mat along their own rest chord.
    // Screen-door rejection would break subpixel blades into moving dots.
    if(draw.vegetationUv.x==-7.)return false;
    float f=draw.surface.z;
    if(f<=0.||f>=1.)return false;
    float sampleId=fract(52.982*fract(dot(floor(pixel),vec2(.06711056,.00583715))));
    return (draw.vegetationUv.x==-4.)!=(sampleId<f);
}

#endif
