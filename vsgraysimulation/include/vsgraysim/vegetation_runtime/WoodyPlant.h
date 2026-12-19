#pragma once
#include <array>
#include "Species.h"
#include <cstdint>
#include <vector>

namespace vsgraysim::vegetation {
using Point = std::array<float,3>;
// Normalized by the measured X/Z crown diameters and total height.
// Negative pigment marks wood. Flexibility is zero at every leaf joint.
struct PlantVertex {
    Point position,normal;
    float pigment,flexibility;
    float across=.5f;
};
struct PlantMesh {
    std::vector<PlantVertex> vertices;
    std::vector<uint32_t> indices;
};
PlantMesh growPlant(uint32_t seed,float crownBase,bool shrub,bool distant,Species species=Species::Broadleaf);
}
