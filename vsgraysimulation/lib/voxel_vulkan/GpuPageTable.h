#pragma once
#include <vsgraysim/asset_runtime/PageVersion.h>
#include <algorithm>
#include <bit>
#include <unordered_map>
#include <vector>

namespace vsgraysim::render {
// Single submission owner. Build a candidate off to the side, then move it
// into the live table only after successful queue submission. In-flight
// descriptors and buffers belong to their frame fence, never to this map.
class GpuPageTable {
public:
    using Version=asset::PageVersion;
    struct Slot {uint32_t index;uint64_t lastUsed;};
    using Map=std::unordered_map<Version,Slot,asset::PageHash>;
    auto begin() const {return entries_.begin();}
    auto end() const {return entries_.end();}
    auto find(Version v) const {return entries_.find(v);}
    bool contains(Version v) const {return entries_.contains(v);}
    const Slot& at(Version v) const {return entries_.at(v);}
    size_t size() const {return entries_.size();}
    bool empty() const {return entries_.empty();}
    void erase(Map::const_iterator i){occupied_.at(i->second.index)=false;entries_.erase(i);}
    void clear(){entries_.clear();occupied_.clear();capacity_=0;}
    void prepare(size_t capacity,size_t expected) {
        if(!empty()||!capacity||capacity>UINT32_MAX)throw std::invalid_argument("invalid GPU page candidate");
        capacity_=uint32_t(capacity);
        occupied_.assign(capacity,false);
        entries_.reserve(std::min(capacity,expected));
    }
    void map(Version v,uint32_t physical,uint64_t serial) {
        if(physical>=capacity_||occupied_[physical]||!entries_.emplace(v,Slot{physical,serial}).second)
            throw std::invalid_argument("invalid physical page binding");
        occupied_[physical]=true;
    }
    static size_t capacity(size_t required,size_t previous,size_t limit,size_t bank,bool idle) {
        if(!required||required>limit||limit>UINT32_MAX||!bank)
            throw std::length_error("invalid GPU working set");
        if(previous>=required&&previous<=limit&&!idle)return previous;
        const size_t growth=required>=4096?required+(required+15)/16:std::bit_ceil(required);
        return std::min(limit,required>bank?required:std::min(growth,bank));
    }
    // An active directory can be reused for many frames without touching
    // every slot. Resolve its last use lazily on the next edit.
    std::vector<uint32_t> victims(const std::vector<bool>& busy,size_t count,bool relocated,
                                  uint64_t active,uint64_t lastUse) const {
        if(!count)return {};
        std::vector<uint64_t> age;
        if(!relocated) {
            age.resize(busy.size());
            for(const auto& [key,s]:entries_)age.at(s.index)=s.lastUsed==active?lastUse:s.lastUsed;
        }
        std::vector<uint32_t> free;
        free.reserve(busy.size());
        for(size_t i=0;i<busy.size();++i)if(!busy[i])free.push_back(uint32_t(i));
        if(count>free.size())throw std::length_error("no available GPU page");
        if(!relocated) {
            auto less=[&](uint32_t a,uint32_t b){return std::tie(age[a],a)<std::tie(age[b],b);};
            if(count<free.size()/4)std::partial_sort(free.begin(),free.begin()+count,free.end(),less);
            else std::sort(free.begin(),free.end(),less);
        }
        free.resize(count);
        return free;
    }
private:
    uint32_t capacity_=0;
    Map entries_;
    std::vector<bool> occupied_;
};
}
