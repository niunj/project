#pragma once
#include <vsgraysim/earth/OrbitalSurface.h>
#include <array>
#include <glm/glm.hpp>

namespace vsgraysim::earth {

// Shared surface contract. Coordinates are quantized exactly once, as for the
// display buffer. Ray tests stay in double precision in Earth-fixed metres.
class OrbitalGeometry {
public:
    using TileKey = std::array<int,3>;
    static glm::vec4 footprint(const TileKey& tile);
    explicit OrbitalGeometry(const OrbitalSurface& source, bool forDrawing = false);
    bool intersect(const glm::dvec3& origin, const glm::dvec3& direction,
                   const std::array<glm::vec4,2>& windows, glm::dvec3& hit) const;

    std::vector<glm::vec3> vertices, normals;
    std::vector<glm::vec2> coords;
    std::vector<uint32_t> elements;
private:
    struct Block {
        glm::vec3 lo, hi;
        uint32_t first, end;
    };
    std::vector<Block> blocks_;
};
}
