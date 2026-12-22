#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace vsgraysim::procedural {
// Coordinates are local metres, Y up, +Z south. No device or scene handles.
using Point = std::array<float,3>;
enum class Finish : uint8_t {
    Siding, Flashing, Frame, Glazing, Concrete, Shutter, Drain, Stone,
    Ice, Bark, Paving, Count
};
struct Patch {
    Finish finish;
    std::array<Point,4> corners; // outward winding
    std::array<float,4> uv{0,0,1,1}; // u0,v0,u1,v1 within a material swatch
};
struct Apron {
    unsigned columns=0, rows=0; // intervals, samples stored row major
    float depth=0;
    std::vector<float> heights;
};
struct Hall {
    Point center; // centre at floor level
    float length, width, eaves, yawRadians;
    // Samples at the four outer corners in chart metres, x varies fastest.
    std::array<float,4> ground;
    float moduleM=3.6f;
    std::array<Apron,2> aprons{}; // -X, +X, left-to-right as viewed from outside
};
enum class Cover : uint8_t { Scree, Firn, Root };
struct Site {
    Point center;
    float dx, dz; // local rise per metre
    float radius;
    Cover cover;
    uint32_t seed;
};
// Generate a non-authoritative presentation layer. Keep the physical shell.
std::vector<Patch> envelope(const Hall&);
std::vector<Patch> groundCluster(const Site&);
}
