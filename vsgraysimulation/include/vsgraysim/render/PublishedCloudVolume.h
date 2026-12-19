#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace vsgraysim::render {
// Immutable optical input extracted from a completed backend thermodynamic volume.
// X is east, Y is up, Z is north. Samples are at cell centres, X varies fastest.
struct PublishedCloudVolume {
    std::string generation, sha256;
    uint64_t revision=0, fieldTick=0;
    std::array<uint32_t,3> size{};
    std::array<float,3> origin{};
    float cellMetres=0;
    std::array<double,2> windTravel{}; // Integrated on the backend cloud clock, east/north metres.
    std::array<float,3> liquidMin{},liquidMax{};  // Optical support, metres in the same chart.
    std::vector<float> liquidKgM3;
};
}
