#pragma once
#include <cstddef>
#include <stdexcept>

namespace vsgraysim::asset {
// Object slots are distinct from total physical cells, surface vertices,
// solver limits and memory. Fragments never consume authored slots.
struct SceneBudget {
    // The complete coastal base occupies 256 slots before user deployments.
    static constexpr std::size_t roots=256+64,fragments=256,objects=roots+fragments;
    std::size_t authored=0,detached=0;
    void add(bool fragment) {
        if(fragment) {
            if(detached==fragments)throw std::invalid_argument("voxel fragment budget exhausted");
            ++detached;
        } else {
            if(authored==roots)throw std::invalid_argument("voxel scene exceeds authored object capacity");
            ++authored;
        }
    }
    std::size_t availableFragments()const noexcept{return fragments-detached;}
    template<class Map> static SceneBudget count(const Map& objects) {
        SceneBudget b;
        for(const auto& item:objects)b.add(!item.second.parentId.empty());
        return b;
    }
};
}
