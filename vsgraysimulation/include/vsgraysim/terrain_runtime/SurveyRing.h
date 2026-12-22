#pragma once
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace vsgraysim::terrain {
// Nonuniform distance rows progress from the surveyed cap to the globe.
// Side order is west/east/north/south, always increasing in the free axis.
struct SurveyPoint {
    std::array<float,3> position,normal;
};
std::vector<SurveyPoint> surveySide(unsigned side,unsigned columns,
    std::span<const float> distances,std::span<const float> heights);
}
