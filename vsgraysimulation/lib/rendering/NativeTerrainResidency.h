#pragma once
#include <vsgraysim/scene_runtime/NativeContentKey.h>
#include <vsgraysim/scene_runtime/NativeEarthDemand.h>
#include <algorithm>
#include <bit>
#include <cstring>
#include <unordered_map>

namespace vsgraysim::render::detail {

// CPU identifiers are logical requests only. Physical indices exist exclusively
// on the graphics queue. A renderer owns one cache, its frame slots own packets.
struct TerrainResidency {
    static constexpr uint32_t maxPages=1024;
    static constexpr uint32_t cacheBytes=maxPages*32;
    static constexpr uint32_t indirectBytes=32+maxPages*8;
    struct Hash {size_t operator()(ContentKey key)const{return size_t(key.digest);}};
    struct Item {
        ContentKey key;
        uint32_t imagePage,chart;
        const NativeEarthDemand::Grid* grid;
        uint32_t ordinal;
    };
    using Ids=std::unordered_map<ContentKey,uint32_t,Hash>;
    Ids ids;
    std::vector<std::array<uint32_t,2>> patches;
    uint32_t base=0,capacity=0;

    // After publication cache hits are guaranteed for the immediately
    // preceding active set. Older entries are speculative; send their DEM
    // again, but only a GPU cache miss may dispatch a builder.
    std::vector<uint32_t> packet(std::span<const Item> items,const TerrainResidency* prior,
                                 bool sameCut,uint64_t& sourceBytes,uint64_t& coverageBytes)const {
        const uint32_t n=uint32_t(ids.size());
        const bool reset=!prior||base!=prior->base||capacity!=prior->capacity;
        std::vector<uint32_t> words{base,capacity,n,uint32_t(reset),uint32_t(patches.size()),uint32_t(sameCut),0,0};
        // A hot request is a previous logical ordinal, never a host
        // physical address. Only newcomers carry a 128-bit content key.
        const bool narrow=std::all_of(patches.begin(),patches.end(),
            [](auto p){return p[0]<(1u<<22);});
        words[6]=uint32_t(narrow);
        words.reserve(8+n+2*patches.size()+items.size());
        if(!sameCut)words.resize(8+n);
        for(auto p:patches) {
            if(narrow)words.push_back((p[0]<<10)|p[1]);
            else words.insert(words.end(),p.begin(),p.end());
        }
        if(sameCut)return words;
        std::unordered_map<const NativeEarthDemand::Grid*,uint32_t> starts;
        for(const auto& item:items) {
            const auto token=8+ids.at(item.key);
            if(!reset)if(auto it=prior->ids.find(item.key);it!=prior->ids.end()) {
                words[token]=0x80000000u|it->second;
                continue;
            }
            const auto index=uint32_t(words.size());
            words[token]=index;
            words.resize(index+8);
            static_assert(sizeof(ContentKey)==16);
            std::memcpy(words.data()+index,&item.key,16);
            const auto* grid=item.grid;
            auto [start,added]=starts.try_emplace(grid,uint32_t(words.size()));
            if(added) {
                words.push_back(std::bit_cast<uint32_t>(grid->bottom));
                words.push_back(std::bit_cast<uint32_t>(grid->range));
                const auto first=words.size();
                words.resize(first+grid->elevations.size());
                std::memcpy(words.data()+first,grid->elevations.data(),grid->elevations.size()*sizeof(float));
                sourceBytes+=(2+grid->elevations.size())*4;
            }
            const uint32_t width=grid->source->dimensions[0];
            const uint32_t x=8*(item.ordinal%(width/8)),z=8*(item.ordinal/(width/8));
            words[index+4]=start->second;
            if(item.imagePage==UINT32_MAX) {
                // Off-camera casters need the exact material average, but
                // never force high-resolution imagery into the visible cache.
                words[index+5]=0x80000000u|uint32_t(words.size());
                const auto& cells=grid->source->pages[item.ordinal]->cells;
                for(uint32_t i=0;i<64;++i)words.push_back(cells[(i/8)*64+i%8].rgba);
                coverageBytes+=256;
            } else words[index+5]=item.imagePage;
            words[index+6]=item.chart;
            words[index+7]=((width+1)<<16)|(z*(width+1)+x);
        }
        return words;
    }
};
}
