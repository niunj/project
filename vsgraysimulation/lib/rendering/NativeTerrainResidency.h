#pragma once
#include <vsgraysim/scene_runtime/NativeContentKey.h>
#include <vsgraysim/scene_runtime/NativeEarthDemand.h>
#include <algorithm>
#include <bit>
#include <array>
#include <unordered_set>
#include <cstring>
#include <unordered_map>
#include <stdexcept>

namespace vsgraysim::render::detail {

// CPU identifiers are logical requests only. Physical indices exist exclusively
// on the graphics queue. A renderer owns one cache, its frame slots own packets.
struct TerrainResidency {
    static constexpr uint32_t shardSize=1024, maxPages=16*shardSize;
    uint32_t groups()const{return (capacity+shardSize-1)/shardSize;}
    static constexpr uint32_t cacheBytes=maxPages*32;
    static constexpr uint32_t indirectBytes=32+maxPages*8;
    struct Hash {size_t operator()(ContentKey key)const{return size_t(key.digest);}};
    struct Item {
        ContentKey key;
        uint32_t imagePage,chart;
        const NativeEarthDemand::Grid* grid;
        uint32_t ordinal;
        std::span<const NativeSolidCell> model{};
    };
    using Ids=std::unordered_map<ContentKey,uint32_t,Hash>;
    Ids ids;
    // Private second bank uses local physical offsets. The directory uses
    // global cell addresses, including offsets within compact model pages.
    bool overlay=false;
    uint32_t models=0;
    std::vector<std::array<uint32_t,2>> patches;
    uint32_t base=0,capacity=0;

    // Keep logical ordinals stable through a reordered demand list. Only
    // survivors outside a shrinking prefix may have to cross a shard boundary.
    // No host copy of physical addresses is needed.
    void retainOrdinals(std::span<const Item> items,const TerrainResidency& prior) {
        if(groups()<2||capacity!=prior.capacity||base!=prior.base||overlay!=prior.overlay)return;
        std::vector<bool> busy(ids.size());
        for(auto& [key,id]:ids) {
            auto old=prior.ids.find(key);
            id=old!=prior.ids.end()&&old->second<ids.size()?old->second:UINT32_MAX;
            if(id!=UINT32_MAX)busy[id]=true;
        }
        uint32_t hole=0;
        for(const auto& item:items) {
            auto& id=ids.at(item.key);
            if(id!=UINT32_MAX)continue;
            while(busy[hole])++hole;
            id=hole++;
        }
    }

    // Conservative range check before choosing a route. A DEM can be
    // referenced by many requests but is transmitted at most once per cut.
    static uint64_t packetBound(std::span<const Item> items,size_t aliases) {
        uint64_t bytes=4*(8+maxPages/shardSize+1)+8ull*aliases+36ull*items.size();
        std::unordered_set<const NativeEarthDemand::Grid*> grids;
        for(const auto& item:items) {
            if(!item.grid)bytes+=item.model.size_bytes();
            else {
                if(item.imagePage==UINT32_MAX)bytes+=256;
                if(grids.insert(item.grid).second)bytes+=8+4ull*item.grid->elevations.size();
            }
        }
        return bytes;
    }

    // After publication cache hits are guaranteed for the immediately
    // preceding active set. Older entries are speculative; send their DEM
    // again, but only a GPU cache miss may dispatch a builder.
    std::vector<uint32_t> packet(std::span<const Item> items,const TerrainResidency* prior,
                                 bool sameCut,uint64_t& sourceBytes,uint64_t& coverageBytes,bool restored=false,uint64_t* modelBytes=nullptr)const {
        const uint32_t n=uint32_t(ids.size());
        if(!capacity||capacity>maxPages||n>capacity)throw std::logic_error("invalid brick partition size");
        const bool reset=!prior||overlay!=prior->overlay||base!=prior->base||capacity!=prior->capacity;
        std::vector<uint32_t> words{base,capacity,n,uint32_t(reset),uint32_t(patches.size()),uint32_t(sameCut),0,0};
        if(overlay)words[0]|=0x80000000u;
        if(restored){
            if(!reset||sameCut)throw std::logic_error("restored bank requires fresh terrain metadata");
            words[3]=2;
        }
        // A hot request is a previous logical ordinal, never a host
        // physical address. Only newcomers carry a 128-bit content key.
        const bool narrow=std::all_of(patches.begin(),patches.end(),
            [](auto p){return p[0]<(1u<<22);});
        words[6]=uint32_t(narrow);
        // Each workgroup owns a contiguous patch range. The low ten bits
        // remain local, preserving compact 32-bit aliases at all pool sizes.
        const uint32_t partitions=groups(),stride=narrow?1u:2u;
        const uint32_t indexStart=8+(sameCut?0:n);
        const uint32_t first=indexStart+(partitions>1?partitions+1:0);
        const size_t payload=first+stride*patches.size();
        const auto previous=[&](const Item& item,uint32_t id){
            if(!reset)if(auto it=prior->ids.find(item.key);it!=prior->ids.end()&&
                it->second/shardSize==id/shardSize)return it->second;
            return UINT32_MAX;
        };
        size_t reserve=payload;
        if(!sameCut&&!restored&&models)for(const auto& item:items) {
            if(!reset&&previous(item,ids.at(item.key))!=UINT32_MAX)continue;
            reserve+=8+item.model.size_bytes()/4;
        }
        else if(!sameCut)reserve+=8ull*n;
        words.reserve(reserve);
        words.resize(payload);
        std::array<uint32_t,maxPages/shardSize> cursor{};
        if(partitions>1) {
            for(auto p:patches)cursor[p[1]/shardSize]+=stride;
            uint32_t at=first;
            for(uint32_t g=0;g<partitions;++g){
                words[indexStart+g]=at;
                at+=cursor[g];
                cursor[g]=words[indexStart+g];
            }
            words[indexStart+partitions]=at;
        }else cursor[0]=first;
        for(auto p:patches) {
            auto& at=cursor[p[1]/shardSize];
            const auto local=p[1]%shardSize;
            if(narrow)words[at++]=(p[0]<<10)|local;
            else {words[at++]=p[0];words[at++]=local;}
        }
        if(sameCut)return words;
        std::unordered_map<const NativeEarthDemand::Grid*,uint32_t> starts;
        for(const auto& item:items) {
            const auto token=8+ids.at(item.key);
            if(auto old=previous(item,token-8);old!=UINT32_MAX) {
                words[token]=0x80000000u|(old%shardSize);
                continue;
            }
            const auto index=uint32_t(words.size());
            words[token]=index;
            words.resize(index+8);
            static_assert(sizeof(ContentKey)==16);
            std::memcpy(words.data()+index,&item.key,16);
            if(restored)continue; // key only, no DEM or colour transfer
            if(!item.grid){
                if(!modelBytes||item.model.empty()||item.model.size()>NativeSolidPage::cellCount)
                    throw std::logic_error("invalid model brick request");
                // Zero stride marks an authored brick. Preserve every bit of
                // the packed surface, including display-only extra chunks.
                words[index+4]=uint32_t(words.size());
                words[index+5]=uint32_t(item.model.size());
                words.resize(words.size()+item.model.size_bytes()/4);
                std::memcpy(words.data()+words[index+4],item.model.data(),item.model.size_bytes());
                *modelBytes+=item.model.size_bytes();
                continue;
            }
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
