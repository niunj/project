#pragma once
#include <array>
#include <cstdint>
#include <string_view>

namespace vsgraysim::vegetation {
enum class Species : uint8_t { Willow, Gum, Pine, Broadleaf, Scrub, Count };
struct SpeciesProfile {
    std::string_view name;
    float stem, spread, leafLength, leafWidth, droop;
    unsigned tiers;
    // Bark and lamina atlas charts, optical transmission and wind response.
    std::array<float,4> material;
    std::array<float,3> pigment;
};
// Visual growth presets. Neither species identification nor measured BRDFs.
inline constexpr std::array<SpeciesProfile,static_cast<size_t>(Species::Count)> speciesLibrary{{
    {"willow",    .030f,.99f,1.24f,.49f,.66f,16,{0,4,.95f,1.17f},{.98f,1.04f,.85f}},
    {"eucalyptus",.023f,.91f,1.17f,.54f,.44f,13,{1,4,.77f,1.07f},{.84f,.97f,1.14f}},
    {"pine",      .033f,.98f,1.08f,.40f,.04f,28,{2,4,.36f,.62f},{.69f,.83f,.82f}},
    {"broadleaf", .030f,1.09f,.88f,1.03f,.14f,16,{0,5,.87f,.96f},{.99f,1.03f,.82f}},
    {"scrub",     .018f,1.08f,.95f,.92f,.09f,12,{1,4,.81f,.89f},{1.03f,.96f,.72f}}
}};
float crownBlend(float distanceM,float heightM);
Species selectSpecies(float height,float width,float depth,float crownBase,uint32_t seed);
Species speciesByName(std::string_view name);
}
