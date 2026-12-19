#pragma once
#include <array>
#include <cstdint>
#include <optional>

// Local XZ chart in metres. Only the visible interface is filtered. The
// simulation owns the datum, currents, hydrodynamics and collision surface.
namespace vsgraysim::nature {
enum class WaterBody : uint32_t { Ocean, Lake, River };
struct Water {
    WaterBody body=WaterBody::Ocean;
    float suspendedMatterPerM=0.f;
    float breaking=1.f;
    float caustics=.55f;
    float fetchM=0.f; // zero uses the body default
    std::optional<std::array<float,2>> currentMps{};
    bool operator==(const Water&) const = default;
};
}

namespace vsgraysim::water {
using XZ=std::array<float,2>;
struct State {
    std::array<float,4> optics; // extinction, breaking, focus, capillary response
    std::array<float,4> flow;   // velocity and two bounded, continuous phases
    float cutoffK;              // radians/m, suppress swell in sheltered water
    float waveGain;
    float amplitudeScale(float waveNumber) const noexcept;
};
void validate(const nature::Water&);
State evaluate(const nature::Water&,double seconds,XZ currentMps);

struct Wake {
    XZ position{};
    double birthSeconds=0.;
    float amplitudeM=0.f,widthM=1.f,radialSpeedMps=0.f,lifetimeSeconds=0.f,waveNumber=1.f;
};
struct Foam {
    XZ position{},direction{0.f,-1.f};
    double birthSeconds=0.;
    float lengthM=1.f,widthM=1.f,strength=0.f,lifetimeSeconds=0.f;
    uint32_t seed=0;
};
struct Impact { Wake wave; Foam bubbles; };
// For splash events reported by the host. Never write the packet back to physics.
Impact impact(const nature::Water&,XZ center,double birthSeconds,float radiusM,float speedMps,uint32_t seed);
struct Ring { XZ center; float radius,amplitude; };
std::optional<Ring> sample(const Wake&,double seconds,XZ currentMps);
}
