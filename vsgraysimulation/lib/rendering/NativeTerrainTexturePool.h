#pragma once

#include <vsgraysim/scene_runtime/NativeContentKey.h>
#include <algorithm>
#include <bit>
#include <map>
#include <unordered_map>
#include <memory>
#include <span>
#include <vector>

namespace vsgraysim::render::detail {

// One physical page is 64 aligned 8x8 charts. The immutable model atlas
// retains its existing UVs. Only terrain goes through this indirection.
class NativeTerrainTexturePool {
public:
    using Source=std::shared_ptr<const std::vector<uint32_t>>;
    static constexpr uint32_t size=64, pixels=size*size, bytes=pixels*4;
    static constexpr uint32_t marker=0x80000000u;
    static constexpr uint32_t feedbackWords=64;
    struct Entry {ContentKey key;uint64_t used=0,revisited=0,installed=0,sampled=0;};
    using Requests=std::map<ContentKey,uint32_t>;
    static constexpr uint32_t maxSlots=32*feedbackWords;
    static constexpr size_t cacheBytes=maxSlots*32,commandBytes=(8+3*maxSlots)*4;
    struct Plan {
        Requests requests;
        std::vector<uint32_t> packet;
        uint32_t deviceCapacity=0;
        // Device plans name logical entries. Reference plans name physical entries.
        uint32_t rasterIndex(size_t index) const {return deviceCapacity?uint32_t(index):table.at(index);}
        std::vector<Entry> slots;
        std::vector<uint32_t> table,dirty;
        std::vector<std::span<const uint32_t>> payloads;
        std::vector<Source> owners;
        // Stream directly into this frame's mapped staging range. Write
        // consecutive rows to avoid scattered writes on write-combined heaps.
        void pack(std::span<uint32_t> dest) const {
            if(dest.size()!=payloads.size()*pixels)throw std::invalid_argument("terrain staging extent");
            for(const auto src:payloads) {
                size_t row=0;
                for(;row<size && (row/8)*512<src.size();++row) {
                    for(size_t col=0;col<size;col+=4) {
                        const size_t tile=4*((row/8)*8+col/8)+2*((row/4)%2)+(col/4)%2;
                        const size_t start=16*tile+4*(row%4);
                        if(start+4<=src.size())std::copy_n(src.data()+start,4,dest.data()+row*size+col);
                        else std::fill_n(dest.data()+row*size+col,4,0u);
                    }
                }
                std::fill(dest.begin()+row*size,dest.begin()+pixels,0u);
                dest=dest.subspan(pixels);
            }
        }
        size_t mappingWords() const {return (table.size()+1)/2;}
        void writeMapping(uint32_t* out) const {
            for(size_t i=0;i<table.size();i+=2)
                out[i/2]=table[i]|((i+1<table.size()?table[i+1]:0u)<<16);
        }
        std::map<const std::vector<uint32_t>*,uint32_t> bases;
    };

    Plan prepare(const std::vector<Source>& sources,uint32_t capacity,uint64_t serial,
                 std::span<const std::weak_ptr<const std::vector<uint32_t>>> hints={},bool onDevice=false) {
        Plan plan;
        if(sources.empty())return plan;
        if(capacity>32*feedbackWords)throw std::invalid_argument("terrain feedback capacity");
        std::erase_if(keys_,[](const auto& pair){return pair.second.source.expired();});
        if(!onDevice) {
            plan.slots=slots_;
            plan.slots.resize(capacity);
        }
        struct KeyHash {
            size_t operator()(const ContentKey& key)const noexcept{return size_t(key.digest);}
        };
        std::unordered_map<ContentKey,uint32_t,KeyHash> resident;
        resident.reserve(capacity);
        for(uint32_t i=0;i<plan.slots.size();++i)
            if(plan.slots[i].used)resident.emplace(plan.slots[i].key,i);
        struct Page {ContentKey key;std::span<const uint32_t> pixels;};
        std::vector<Page> pages;
        bool hasMiss=false;
        for(const auto& source:sources) {
            if(!plan.bases.emplace(source.get(),uint32_t(pages.size())).second)continue;
            auto& cache=keys_[source.get()];
            if(cache.source.expired()) {
                cache.keys.clear();
                for(size_t first=0;first<source->size();first+=pixels) {
                    auto data=std::span(*source).subspan(first,std::min<size_t>(pixels,source->size()-first));
                    ContentKey key;
                    key.add(std::as_bytes(data));
                    cache.keys.push_back(key);
                }
                cache.source=source;
            }
            size_t first=0;
            for(const auto& key:cache.keys) {
                pages.push_back({key,std::span(*source).subspan(first,std::min<size_t>(pixels,source->size()-first))});
                first+=pixels;
                if(onDevice)continue;
                if(auto slot=resident.find(key);slot!=resident.end()) {
                    auto& entry=plan.slots[slot->second];
                    // Two distinct presentations earn short-term protection.
                    // Duplicate references in one draw must not promote a page.
                    if(entry.used!=serial)entry.revisited=serial;
                    entry.used=serial;
                }
                else hasMiss=true;
            }
        }
        // Reserve every hit before assigning misses. The same physical tile
        // can appear in several logical tables without duplicate transfers.
        plan.table.reserve(pages.size());
        if(onDevice) {
            plan.deviceCapacity=capacity;
            plan.owners=sources;
            const bool reset=capacity!=deviceCapacity_;
            std::vector<ContentKey> unique;
            for(const auto& page:pages) {
                auto [it,added]=plan.requests.emplace(page.key,uint32_t(unique.size()));
                if(added)unique.push_back(page.key);
                plan.table.push_back(it->second);
            }
            if(unique.size()>capacity)throw std::length_error("terrain texture working set exceeds physical atlas");
            const uint32_t n=uint32_t(unique.size());
            auto& words=plan.packet;
            words={0,capacity,n,uint32_t(reset),uint32_t(pages.size()),uint32_t(serial),uint32_t(feedbackSerial_),0};
            words.insert(words.end(),recent_.begin(),recent_.end());
            words.resize(words.size()+n);
            words.insert(words.end(),plan.table.begin(),plan.table.end());
            for(size_t j=0;j<pages.size();++j) {
                const uint32_t token=8+feedbackWords+plan.table[j];
                if(words[token])continue;
                if(!reset)if(auto prior=active_.find(pages[j].key);prior!=active_.end()) {
                    words[token]=marker|prior->second;
                    continue;
                }
                // Formerly inactive pages are speculative. Only a GPU miss
                // will fetch the payload across PCIe from the mapped packet.
                auto key=pages[j].key;
                words[token]=uint32_t(words.size());
                words.insert(words.end(),{uint32_t(key.digest),uint32_t(key.digest>>32),
                                          uint32_t(key.second),uint32_t(key.second>>32),uint32_t(plan.payloads.size())});
                plan.payloads.push_back(pages[j].pixels);
            }
            words[7]=uint32_t(words.size());
            return plan;
        }
        if(!hasMiss) {
            for(const auto& page:pages)plan.table.push_back(resident.at(page.key));
            return plan;
        }
        // Re-rank on misses only. Hints resolve through the last known
        // content keys, so an edited/recycled source cannot pin stale texels.
        plan.owners=sources;
        std::vector<uint8_t> hot(capacity);
        for(const auto& hint:hints)if(auto ptr=hint.lock()) {
            auto cached=keys_.find(ptr.get());
            if(cached==keys_.end())continue;
            for(const auto& key:cached->second.keys)
                if(auto pos=resident.find(key);pos!=resident.end())hot[pos->second]=1;
        }
        std::vector<uint32_t> free;
        for(uint32_t i=0;i<capacity;++i)if(plan.slots[i].used!=serial)free.push_back(i);
        std::stable_sort(free.begin(),free.end(),[&](auto a,auto b){
            const auto rank=[&](uint32_t id) {
                const auto& slot=plan.slots[id];
                if(!slot.used)return 0;
                if(slot.sampled&&serial-slot.sampled<=32)return 4;
                if(hot[id])return 3;
                return slot.revisited&&serial-slot.revisited<=96?2:1;
            };
            if(rank(a)!=rank(b))return rank(a)<rank(b);
            return plan.slots[a].used<plan.slots[b].used;
        });
        size_t next=0;
        for(const auto& page:pages) {
            auto [it,inserted]=resident.try_emplace(page.key,0);
            if(inserted) {
                const uint32_t slot=free.at(next++);
                it->second=slot;
                plan.slots[slot]={page.key,serial,0,serial};
                plan.dirty.push_back(slot);
                plan.payloads.push_back(page.pixels);
            }
            plan.table.push_back(it->second);
        }
        return plan;
    }
    void commit(Plan& plan) {
        slots_=std::move(plan.slots);
        active_=std::move(plan.requests);
        deviceCapacity_=plan.deviceCapacity;
    }
    uint32_t deviceFeedback(std::span<const uint32_t> words,uint64_t serial) {
        uint32_t hits=0;
        for(auto w:words)hits+=std::popcount(w);
        if(serial>feedbackSerial_&&words.size()==feedbackWords) {
            std::copy(words.begin(),words.end(),recent_.begin());
            feedbackSerial_=serial;
        }
        return hits;
    }
    // The fence may complete after another submission recycled this slot.
    uint32_t feedback(std::span<const uint32_t> words,uint64_t serial) {
        uint32_t hits=0;
        for(size_t i=0;i<words.size();++i) {
            for(auto mask=words[i];mask;mask&=mask-1) {
                const size_t id=32*i+std::countr_zero(mask);
                if(id>=slots_.size())continue;
                auto& entry=slots_[id];
                if(entry.installed&&entry.installed<=serial) {
                    entry.sampled=std::max(entry.sampled,serial);
                    ++hits;
                }
            }
        }
        return hits;
    }
    void reset(){slots_.clear();keys_.clear();active_.clear();deviceCapacity_=0;recent_={};feedbackSerial_=0;}
private:
    struct Cached {std::weak_ptr<const std::vector<uint32_t>> source;std::vector<ContentKey> keys;};
    std::map<const std::vector<uint32_t>*,Cached> keys_;
    std::vector<Entry> slots_;
    Requests active_;
    uint32_t deviceCapacity_=0;
    uint64_t feedbackSerial_=0;
    std::array<uint32_t,feedbackWords> recent_{};
};

}
