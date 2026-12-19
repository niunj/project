#pragma once
#include <array>
#include <cstdint>

namespace vsgraysim::vegetation {
// Rest shape in local metres. Keep the stem centre separate from the two
// edges so a gust can bend the blade about its root without changing width.
struct BladeSection {
    std::array<float,3> center,edge;
};
struct GrassBlade {
    static constexpr unsigned segments=8;
    std::array<BladeSection,segments+1> sections;
    float dryness;
};
struct GrassPatch {
    float length, dryFraction, lodging, layAngle, slopeX, slopeZ;
};
GrassPatch grassPatch(float x,float z,float length,float light,float slopeX,float slopeZ);
GrassBlade grassBlade(const GrassPatch&,float bearing,uint32_t seed);
}
