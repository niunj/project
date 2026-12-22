#include "GpuComputedResourcePool.h"

namespace vsgraysim::render {
void GpuComputedResourcePool::attachLedger(std::shared_ptr<GpuCacheLedger> ledger){
    std::lock_guard guard(lock_);
    if(!ledger_)ledger_=std::move(ledger);
}
GpuComputedResourcePool::Lease GpuComputedResourcePool::pin(const compute::Key& key,const std::weak_ptr<void>& identity){
    std::lock_guard guard(lock_);
    auto i=entries_.find(key.value);
    if(i==entries_.end()||i->second!=identity.lock()||!i->second->published)return {};
    i->second->touched=++clock_;
    i->second->lastFrame=frame_;
    return {nullptr,i->second,key,false};
}
void GpuComputedResourcePool::retireFrame(uint64_t lifetime){
    std::lock_guard guard(lock_);
    ++frame_;
    for(auto it=entries_.begin();it!=entries_.end();){
        auto& entry=it->second;
        if(!entry->published||entry.use_count()!=1)entry->lastFrame=frame_;
        const auto scale=entry->layer==GpuQualityPlan::Layer::Atmosphere?4u:
                         entry->layer==GpuQualityPlan::Layer::Weather?2u:1u;
        if((frame_-entry->lastFrame)/scale>lifetime){
            stats_.resident-=entry->bytes;
            ++stats_.evictions;
            it=entries_.erase(it);
        }else ++it;
    }
    trim();
}
void GpuComputedResourcePool::trim(){
    while(stats_.resident>stats_.budget){
        auto oldest=entries_.end();
        for(auto it=entries_.begin();it!=entries_.end();++it) {
            if(!it->second->published||it->second.use_count()!=1)continue;
            auto rank=[&](const Entry& e){
                // Let stale high-priority products cool down as well.
                auto tier=unsigned(e.layer)*2+e.priority;
                if(frame_-e.lastFrame>60)tier/=2;
                return std::pair{tier,e.touched};
            };
            if(oldest==entries_.end()||rank(*it->second)<rank(*oldest->second))oldest=it;
        }
        if(oldest==entries_.end())break; // pinned by a recording or submitted frame
        stats_.resident-=oldest->second->bytes;
        entries_.erase(oldest);
        ++stats_.evictions;
    }
}
void GpuComputedResourcePool::setBudget(uint64_t bytes){
    std::lock_guard guard(lock_);
    stats_.budget=bytes;
    trim();
}
GpuComputedResourcePool::Lease GpuComputedResourcePool::reserve(compute::Key key,
        std::type_index type,std::string layout,unsigned limit,bool recycle,GpuQualityPlan::Layer layer,uint8_t priority){
    std::unique_lock guard(lock_);
    const auto thread=std::this_thread::get_id();
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::milliseconds(2);
    bool bypass=false;
    for(;;){
        auto found=entries_.find(key.value);
        if(found==entries_.end())break;
        auto& entry=found->second;
        if(entry->type!=type||entry->layout!=layout)throw std::invalid_argument("GPU recipe layout mismatch");
        if(entry->published){
            entry->priority=frame_-entry->lastFrame>60?priority:std::max(entry->priority,priority);
            ++stats_.hits;
            entry->touched=++clock_;entry->lastFrame=frame_;
            return {this,entry,std::move(key),false};
        }
        // No GPU wait, no dependency on a future frame of this recorder.
        // A stalled producer cannot block an independent viewport indefinitely.
        if(entry->recorder==thread||std::chrono::steady_clock::now()>=deadline){bypass=true;break;}
        ready_.wait_until(guard,deadline);
    }
    auto slot=std::make_shared<Entry>(Entry{type,std::move(layout),{},thread,0,++clock_});
    slot->lastFrame=frame_;
    slot->recyclable=recycle;
    slot->layer=layer;slot->priority=priority;
    ++stats_.builds;
    if(bypass||!stats_.budget){
        ++stats_.bypasses;
        return {nullptr,std::move(slot),std::move(key),true};
    }
    // Reuse allocation only when all submitted readers have released their
    // leases. Keep a short version ring for views a few frames apart.
    auto oldest=entries_.end();
    unsigned versions=0;
    for(auto it=entries_.begin();it!=entries_.end();++it){
        auto& e=it->second;
        if(e->type!=type||e->layout!=slot->layout||!e->published)continue;
        ++versions;
        if(e.use_count()==1&&(oldest==entries_.end()||e->touched<oldest->second->touched))oldest=it;
    }
    if(oldest!=entries_.end()&&(versions>=limit||stats_.resident>=stats_.budget)){
        if(recycle&&oldest->second->recyclable){
            slot->object=std::move(oldest->second->object);
            slot->bytes=oldest->second->bytes;
            slot->credit=std::move(oldest->second->credit);
            ++stats_.recycles;
        }else{
            // An import brings its own backing store. Keep the version ring
            // bounded without ever overwriting an outstanding reader.
            stats_.resident-=oldest->second->bytes;
            ++stats_.evictions;
        }
        entries_.erase(oldest);
    }
    entries_.emplace(key.value,slot);
    return {this,std::move(slot),std::move(key),true};
}
void GpuComputedResourcePool::account(Lease& lease,uint64_t size){
    std::lock_guard guard(lock_);
    lease.entry_->bytes=size;
    if(!lease.owner_)return;
    stats_.resident+=size;
    trim();
    if(ledger_&&stats_.resident<=stats_.budget)lease.entry_->credit=ledger_->reserve(size);
    if(stats_.resident>stats_.budget||(ledger_&&!lease.entry_->credit)){
        stats_.resident-=size;
        entries_.erase(lease.key_.value);
        lease.owner_=nullptr;
        ++stats_.bypasses;
        ready_.notify_all();
    }
}
void GpuComputedResourcePool::finish(Lease& lease,bool submitted)noexcept{
    std::lock_guard guard(lock_);
    if(submitted)lease.entry_->published=true;
    else {
        stats_.resident-=lease.entry_->bytes;
        entries_.erase(lease.key_.value);
        ++stats_.aborted;
    }
    ready_.notify_all();
}
}
