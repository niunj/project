#pragma once
#include <array>
#include <cstdint>
#include <istream>
#include <vector>

namespace vsgraysim::vegetation {
// Immutable display asset. Positions relative to measured crown spans and root.
// Direction of normal is the surface normal, length = .5 + .5 * diffuse sky access.
struct TreePart {
    using Vertex=std::array<int16_t,8>;
    std::vector<Vertex> vertices;
    std::vector<uint32_t> indices;
};
TreePart readTreePart(std::istream& input);
}
