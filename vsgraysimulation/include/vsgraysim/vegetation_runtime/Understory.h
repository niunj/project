#pragma once
#include "Species.h"
#include <vector>
namespace vsgraysim::vegetation {
enum class DebrisKind { Mat, Leaf, Twig, Rosette };
struct ForestSample {
    float x,z,azimuth,radius,aspect,rise;
    DebrisKind kind;
};
// Offsets from the stem in metres. Acceptance and slope come from the
// receiving terrain tile. A changed viewpoint never resamples the distribution.
std::vector<ForestSample> forestSamples(uint32_t seed,Species species,float width,float depth);
}
