#pragma once
#include "Species.h"
#include <span>

namespace vsgraysim::vegetation {
// Local-space metres, y up. The directional transfer of neighbouring crowns
// is independent of weather, lighting colour, camera, wind and geometry LOD.
struct CrownVolume {
    std::array<float,3> center,radii;
    Species species;
};
struct CrownTransport {
    static constexpr int azimuths=16,levels=5;
    using Field=std::array<float,azimuths*levels>;
    Field direct{},scattered{};
    float sky=1;
    struct Sample {float direct,scattered;};
    Sample sample(const std::array<float,3>& direction)const;
    static CrownTransport bake(const CrownVolume& receiver,std::span<const CrownVolume> neighbours);
};
}
