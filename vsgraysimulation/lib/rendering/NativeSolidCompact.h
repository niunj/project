#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace vsgraysim::render::detail {

struct NativeSolidCompactBrick {
    uint32_t chunk{},offset{};
    // Each occupancy word is followed by the number of active cells before it.
    std::array<uint32_t,32> masksAndRanks{};
};

struct NativeSolidCompactPages {
    std::vector<std::vector<NativeSolidCell>> chunks;
    std::unordered_map<size_t,NativeSolidCompactBrick> bricks;
};

inline NativeSolidCompactPages compactNativeSolidPages(const NativeSolidInstance& instance) {
    constexpr auto cellsPerPage=NativeSolidPage::cellCount;
    constexpr size_t bricksPerRegion=64;
    constexpr uint32_t activeFlags=NativeSolidCell::Occupied|NativeSolidCell::Thin;
    NativeSolidCompactPages result;
    size_t activeRegion=std::numeric_limits<size_t>::max();
    for(size_t brick=0;brick<instance.pages.size();++brick) {
        const auto& page=instance.pages[brick];
        if(!page)continue;
        const auto& display=page->displayCells;
        if(!display.empty()&&display.size()<cellsPerPage)continue;

        NativeSolidCompactBrick packed;
        uint32_t active=0;
        size_t extraRecords=0;
        bool valid=true;
        for(uint32_t word=0;word<cellsPerPage/32&&valid;++word) {
            packed.masksAndRanks[2*word+1]=active;
            for(uint32_t bit=0;bit<32;++bit) {
                const auto cell=word*32+bit;
                if(((page->cells[cell].surface>>24u)&activeFlags)==0)continue;
                packed.masksAndRanks[2*word]|=uint32_t{1}<<bit;
                ++active;
                if(display.empty())continue;
                const auto patch=std::bit_cast<NativeSolidDisplayPatch>(display[cell]);
                const auto layers=patch.layerCount();
                if(!layers)continue;
                const size_t count=2u*size_t(layers);
                if(layers>NativeSolidPage::maximumExtraLayers||patch.firstLayer<cellsPerPage||
                   size_t(patch.firstLayer)+count>display.size()) {
                    valid=false;
                    break;
                }
                extraRecords+=count;
            }
        }
        const size_t records=2u*active+extraRecords;
        if(!valid||!active||records>=cellsPerPage)continue;
        const auto region=brick/bricksPerRegion;
        if(region!=activeRegion||result.chunks.back().size()+records>cellsPerPage) {
            activeRegion=region;
            result.chunks.emplace_back().reserve(cellsPerPage);
        }
        auto& chunk=result.chunks.back();
        packed.chunk=uint32_t(result.chunks.size()-1);
        packed.offset=uint32_t(chunk.size());
        chunk.resize(chunk.size()+2u*active);
        size_t base=packed.offset;
        for(uint32_t word=0;word<cellsPerPage/32;++word) {
            for(auto mask=packed.masksAndRanks[2*word];mask;mask&=mask-1u) {
                const auto cell=word*32+uint32_t(std::countr_zero(mask));
                chunk[base++]=page->cells[cell];
                NativeSolidDisplayPatch patch=display.empty()?NativeSolidDisplayPatch{}:
                    std::bit_cast<NativeSolidDisplayPatch>(display[cell]);
                if(patch.layerCount()) {
                    const auto first=display.begin()+patch.firstLayer;
                    patch.firstLayer=uint32_t(chunk.size()-packed.offset);
                    chunk.insert(chunk.end(),first,first+2u*patch.layerCount());
                }
                chunk[base++]=std::bit_cast<NativeSolidCell>(patch);
            }
        }
        result.bricks.emplace(brick,std::move(packed));
    }
    return result;
}

}
