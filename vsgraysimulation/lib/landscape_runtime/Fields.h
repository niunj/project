#pragma once
#include <vsgraysim/nature/Landscape.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
namespace vsgraysim::nature {
struct Snapshot::Data {
    std::uint64_t revision=0;
    std::weak_ptr<const Data> parent;
    Profile profile;
    bool authored=false;
    std::map<LayerId,GroundLayer> ground;
    std::map<LayerId,WaterLayer> water;
    std::map<LayerId,PlantLayer> plants;
};
namespace detail {
inline void require(bool ok,const char* message) { if(!ok)throw std::invalid_argument(message); }
inline bool finite(XZ p){return std::isfinite(p.x)&&std::isfinite(p.z);}
inline void check(Region b) {
    require(finite(b.min)&&finite(b.max)&&b.min.x<b.max.x&&b.min.z<b.max.z&&
        std::isfinite(b.max.x-b.min.x)&&std::isfinite(b.max.z-b.min.z),"invalid chart bounds");
}
void check(const WaterLayer&);
std::optional<WaterHit> sampleWater(const WaterLayer&,XZ);
}
}
