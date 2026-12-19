#pragma once
#include <cstdint>
#include <array>
#include <vector>

namespace vsgraysim::vegetation {
// Normalized root coordinates are common to all levels. Fan members 4+
// form the shorter second crown. The GPU rotates both around a world seed.
struct Leaf {
    float u, v;
    uint8_t cohort, member;
    bool curved;
    bool operator==(const Leaf&) const = default;
};
std::vector<Leaf> meadow(unsigned level);
// Sprays sit on the envelope instead of growing from the soil.
std::vector<Leaf> shrubSprays();
// Relative heights in the observed cover envelope. The bottom layer
// fills small gaps. Open upper layers retain parallax and a broken silhouette.
inline constexpr std::array grassStrata{.26f,.57f,.91f};
inline constexpr std::array scrubStrata{.60f,.94f};
struct PatchSelection {
    unsigned level;
    bool blades, turf, shrub, sprays;
};
PatchSelection select(float distanceSquared, bool turf, bool shrub);
}
