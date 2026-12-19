#pragma once

#include <vsgraysim/water_runtime/WaterRuntime.h>
#include <array>
#include <cstdint>

namespace vsgraysim::nature {

struct Terrain {
    float heightBlend=.72f;
    float relief=1.f;
    float wetMarginM=.34f;
    bool operator==(const Terrain&) const = default;
};
struct Vegetation {
    float transmission=.72f;
    float flexibility=1.f;
    float shelter=.35f;
    bool operator==(const Vegetation&) const = default;
};
struct Profile {
    Water water;
    Terrain terrain;
    Vegetation vegetation;
    bool operator==(const Profile&) const = default;
};
struct Conditions {
    double seconds=0,headingDegrees=0,windAzimuthDegrees=0;
    float windMps=0,wetness=0,snow=0;
    std::array<float,2> currentXZ{};
};
using Channels=std::array<float,4>;
struct alignas(16) SurfaceParameters {
    Channels ground;  // height contrast, relief, wet margin in metres, dampness
    Channels plants;  // transmission, shelter, snow weight, gust phase
    Channels water;   // extra extinction, breaker response, caustics, short-wave response
    Channels flow;    // velocity in chart m/s, two periodic ripple phases
};
static_assert(sizeof(SurfaceParameters)==64);
struct Frame {
    std::array<float,2> windXZ;
    Channels grassWind;
    SurfaceParameters surface;
    water::State waterState;
};
void validate(const Profile&);
Frame evaluate(const Profile&,const Conditions&);

}
