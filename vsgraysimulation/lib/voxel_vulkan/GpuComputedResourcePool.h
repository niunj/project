#pragma once
#include <vsgraysim/compute/Recipe.h>
#include "GpuCacheLedger.h"
#include "GpuQualityPlan.h"
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <typeindex>
#include <unordered_map>

namespace vsgraysim::render {

// A pool belongs to exactly one VkDevice and one ordered graphics queue.
// Producers publish only after successful queue submission and a shader-read
// transition. A frame owns its lease through the fence, even after eviction.
class GpuComputedResourcePool {
    struct Entry {
        std::type_index type;
        std::string layout;
        std::shared_ptr<void> object;
        std::thread::id recorder;
        uint64_t bytes=0,touched=0,lastFrame=0;
        bool published=false;
        bool recyclable=true;
        GpuQualityPlan::Layer layer=GpuQualityPlan::Layer::Transient;
        uint8_t priority=1;
        std::shared_ptr<void> credit;
    };
    using Table=std::unordered_map<std::string,std::shared_ptr<Entry>>;
public:
    struct Stats {
        uint64_t resident=0,budget=0,hits=0,builds=0,evictions=0,recycles=0,bypasses=0,aborted=0;
    };
    class Lease {
        friend class GpuComputedResourcePool;
        GpuComputedResourcePool* owner_=nullptr;
        std::shared_ptr<Entry> entry_;
        compute::Key key_;
        bool producer_=false,prepared_=false;
        Lease(GpuComputedResourcePool* owner,std::shared_ptr<Entry> entry,compute::Key key,bool producer)
            :owner_(owner),entry_(std::move(entry)),key_(std::move(key)),producer_(producer){}
    public:
        Lease()=default;
        Lease(const Lease&)=delete;
        Lease(Lease&& other)noexcept{swap(other);}
        Lease& operator=(Lease other)noexcept{swap(other);return *this;}
        ~Lease(){if(producer_&&owner_)owner_->finish(*this,false);}
        void swap(Lease& o)noexcept{
            std::swap(owner_,o.owner_);entry_.swap(o.entry_);
            key_.value.swap(o.key_.value);std::swap(producer_,o.producer_);std::swap(prepared_,o.prepared_);
        }
        explicit operator bool()const noexcept{return bool(entry_);}
        std::weak_ptr<void> identity()const noexcept{return entry_;}
        bool needsCompute()const noexcept{return producer_&&!prepared_;}
        // A replica already has a GPU copy queued for recording. Do not
        // advertise it to other recorders before the submission succeeds.
        void prepared(){if(!producer_)throw std::logic_error("not a producer");prepared_=true;}
        const compute::Key& key()const noexcept{return key_;}
        template<class T> T& get()const{
            if(!entry_||entry_->type!=typeid(T))throw std::logic_error("invalid GPU computation type");
            return *static_cast<T*>(entry_->object.get());
        }
        // A history consumer pins an immutable version even if it was
        // evicted from the lookup table or bypassed the device budget.
        Lease retain()const {
            if(!entry_||producer_)throw std::logic_error("unpublished GPU computation");
            return Lease(nullptr,entry_,key_,false);
        }
        void submitted()noexcept{
            if(producer_&&owner_)owner_->finish(*this,true);
            producer_=false;
        }
    };
    explicit GpuComputedResourcePool(uint64_t budget=32ull<<20){stats_.budget=budget;}
    Stats stats()const{std::lock_guard guard(lock_);return stats_;}
    bool contains(const compute::Key& key)const{
        std::lock_guard guard(lock_);
        return entries_.contains(key.value);
    }
    void setBudget(uint64_t bytes);
    void attachLedger(std::shared_ptr<GpuCacheLedger> ledger);
    // The caller must pin the exact published allocation, never an older
    // handle whose backing store may have been recycled for a new key.
    Lease pin(const compute::Key& key, const std::weak_ptr<void>& identity);

    // Age by completed device frames, independent of wall clock or simulation pause.
    void retireFrame(uint64_t lifetime=120);
    // layout must encode format, extent, usage and subresource ranges.
    // The builder is invoked outside the lock and returns exclusively owned storage.
    template<class T,class Factory>
    Lease acquire(compute::Key key,std::string layout,Factory create,unsigned versions=3,bool recycle=true,
                  GpuQualityPlan::Layer layer=GpuQualityPlan::Layer::Transient,uint8_t priority=1) {
        if(!versions||key.value.empty()||layout.empty())throw std::invalid_argument("empty GPU product identity");
        auto ticket=reserve(std::move(key),typeid(T),std::move(layout),versions,recycle,layer,priority);
        if(!ticket.entry_->object){
            std::unique_ptr<T> object=create();
            if(!object||!object->bytes)throw std::runtime_error("empty GPU allocation");
            auto size=object->bytes;
            ticket.entry_->object=std::move(object);
            account(ticket,size);
        }
        return ticket;
    }
private:
    Lease reserve(compute::Key,std::type_index,std::string,unsigned,bool,GpuQualityPlan::Layer,uint8_t);
    void account(Lease&,uint64_t);
    void finish(Lease&,bool)noexcept;
    void trim();
    mutable std::mutex lock_;
    std::condition_variable ready_;
    Table entries_;
    std::shared_ptr<GpuCacheLedger> ledger_;
    Stats stats_;
    uint64_t clock_=0,frame_=0;
};
}
