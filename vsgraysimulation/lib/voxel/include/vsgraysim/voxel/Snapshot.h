#pragma once
#include <vsgraysim/core/Types.h>
#include <vsgraysim/voxel/Grid.h>
#include <atomic>
#include <cmath>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace vsgraysim::voxel {

// Within one world, pose and time can advance without invalidating pages.
struct Version {
    core::Tick tick;
    core::Revision revision,content;
    static constexpr uint64_t limit=1'000'000'000'000ULL;
    bool valid() const noexcept {
        return tick.value<=limit&&revision.value<=limit&&content.value&&content.value<=revision.value;
    }
    Version advance(bool step,bool contentChanged) const {
        if(!valid()||revision.value==limit||(step&&tick.value==limit))
            throw std::overflow_error("voxel version exhausted");
        return {core::Tick{tick.value+step},core::Revision{revision.value+1},core::Revision{content.value+contentChanged}};
    }
};
struct Snapshot {
    Volume volume;
    MaterialPartition materials;
    uint64_t tick=0,revision=1,contentRevision=1;
    double fixedStep=.02;
    explicit Snapshot(Grid grid):volume(grid),materials(grid.size()){}
    double timeSeconds() const noexcept {return tick*fixedStep;}
};
template<class T> Version versionOf(const T& value) {
    return {core::Tick{value.tick},core::Revision{value.revision},core::Revision{value.contentRevision}};
}
template<class T> void advance(T& state,bool step,bool contentChanged) {
    const auto next=versionOf(state).advance(step,contentChanged);
    state.tick=next.tick.value;
    state.revision=next.revision.value;
    state.contentRevision=next.content.value;
}

// One owner writes. Preparation may fail or read the old snapshot. The ring
// is preallocated so publication after successful preparation cannot allocate.
template<class T=Snapshot,size_t Capacity=512>
class SnapshotStore {
    static_assert(Capacity>=2);
public:
    using Ptr=std::shared_ptr<const T>;
    Ptr current() const noexcept {return std::atomic_load(&current_);}
    std::vector<Ptr> history() const {
        std::lock_guard<std::mutex> guard(mutex_);
        std::vector<Ptr> result;
        result.reserve(size_);
        for(size_t i=0;i<size_;++i)result.push_back(ring_[(start_+i)%Capacity]);
        return result;
    }
    template<class Prepare> void publish(Ptr next,Prepare&& prepare) {
        if(!next||!versionOf(*next).valid()||!std::isfinite(next->timeSeconds()))
            throw std::invalid_argument("invalid voxel publication");
        if constexpr(std::is_same_v<T,Snapshot>) {
            if(next->materials.size()!=next->volume.grid().size()||
               !std::isfinite(next->fixedStep)||next->fixedStep<=0)
                throw std::invalid_argument("inconsistent voxel snapshot");
        }
        const auto previous=current();
        if(previous&&(next->revision!=previous->revision+1||next->tick<previous->tick||
           next->tick>previous->tick+1||next->contentRevision<previous->contentRevision||
           next->contentRevision>previous->contentRevision+1))
            throw std::logic_error("stale or discontinuous voxel publication");
        if(preparing_)throw std::logic_error("recursive voxel publication");
        preparing_=true;
        try {prepare(next);}
        catch(...){preparing_=false;throw;}
        preparing_=false;
        std::lock_guard<std::mutex> guard(mutex_);
        if(previous&&previous->tick==next->tick)while(size_)pop();
        if(size_==Capacity)pop();
        ring_[(start_+size_)%Capacity]=next;
        ++size_;
        while(size_>2&&ring_[(start_+1)%Capacity]->timeSeconds()<next->timeSeconds()-2.)pop();
        std::atomic_store(&current_,std::move(next));
    }
    void publish(Ptr next){publish(std::move(next),[](const Ptr&){});}
private:
    void pop() noexcept {ring_[start_].reset();start_=(start_+1)%Capacity;--size_;}
    mutable std::mutex mutex_;
    Ptr current_;
    std::array<Ptr,Capacity> ring_{};
    size_t start_=0,size_=0;
    bool preparing_=false;
};
}
