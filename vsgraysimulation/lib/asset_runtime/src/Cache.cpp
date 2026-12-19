#include <vsgraysim/asset_runtime/Cache.h>
#include <vsgraysim/task_runtime/TaskExecutor.h>
#include <list>
#include <unordered_map>

namespace vsgraysim::asset {
namespace {
struct Hash {
    size_t operator()(const Key& k)const noexcept {
        size_t value=size_t(k.kind);
        auto mix=[&](size_t part){value^=part+0x9e3779b9+(value<<6)+(value>>2);};
        for(auto* s:{&k.source,&k.version,&k.variant})mix(std::hash<std::string>{}(*s));
        mix(std::hash<uint64_t>{}(k.chunk));
        return value;
    }
};
thread_local const Cache* loading=nullptr;
struct Guard {
    const Cache* prior=loading;
    explicit Guard(const Cache* owner){loading=owner;}
    ~Guard(){loading=prior;}
};
}

struct Cache::Impl {
    using Pool=tasks::TaskExecutor<2>;
    struct Entry {
        explicit Entry(std::type_index t):type(t){}
        std::type_index type;
        std::promise<std::shared_ptr<const void>> promise;
        std::shared_future<std::shared_ptr<const void>> future=promise.get_future().share();
        size_t bytes=0;
        std::list<Key>::iterator position;
        bool ready=false;
    };
    Limits limits;
    std::mutex mutex;
    Stats stats;
    std::list<Key> lru;
    std::unordered_map<Key,std::shared_ptr<Entry>,Hash> slots;
    // Last member drains all queued work before cache state is destroyed.
    std::unique_ptr<Pool> pool;
    explicit Impl(Limits l):limits(l) {
        if(!l.entries||!l.queue||!l.workers||l.workers>64)throw std::invalid_argument("invalid asset cache limits");
    }
    using Retired=std::vector<std::shared_ptr<Entry>>;
    void evict(size_t bytes,size_t count,Retired& retired) {
        while(!lru.empty()&&(stats.bytes>bytes||lru.size()>count)) {
            auto it=slots.find(lru.back());
            retired.push_back(it->second);
            stats.bytes-=it->second->bytes;
            ++stats.evicted;
            lru.pop_back();
            slots.erase(it);
        }
    }
};

Cache::Cache(Limits l):impl_(std::make_unique<Impl>(l)){}
Cache::~Cache(){impl_->pool.reset();}
Cache& Cache::shared(){static Cache instance;return instance;}
Stats Cache::stats() const {
    auto& s=*impl_;
    std::lock_guard guard(s.mutex);
    auto stats=s.stats;
    stats.entries=s.lru.size();
    return stats;
}
void Cache::trim(size_t bytes) {
    Impl::Retired retired;
    std::lock_guard guard(impl_->mutex);
    impl_->evict(bytes,bytes?impl_->limits.entries:0,retired);
}
void Cache::invalidate(Kind kind,const std::string& source) {
    auto& s=*impl_;
    Impl::Retired retired;
    std::lock_guard guard(s.mutex);
    for(auto it=s.slots.begin();it!=s.slots.end();) {
        if(it->first.kind!=kind||it->first.source!=source){++it;continue;}
        retired.push_back(it->second);
        if(it->second->ready) {
            s.stats.bytes-=it->second->bytes;
            s.lru.erase(it->second->position);
        }
        it=s.slots.erase(it);
    }
}

std::shared_future<std::shared_ptr<const void>> Cache::acquire(Key key,std::type_index type,
    std::function<Value()> loader,bool async,Priority priority) {
    if(key.source.empty()||key.version.empty())throw std::invalid_argument("unversioned asset");
    auto& s=*impl_;
    std::unique_lock lock(s.mutex);
    if(auto found=s.slots.find(key);found!=s.slots.end()) {
        const auto& entry=*found->second;
        if(entry.type!=type)throw std::logic_error("asset type does not match variant");
        if(entry.ready) {
            s.lru.splice(s.lru.begin(),s.lru,entry.position);
            ++s.stats.hits;
        } else {
            if(loading==this)throw std::logic_error("nested asset job cannot wait on a pending job");
            ++s.stats.joined;
        }
        return entry.future;
    }
    if(async&&loading==this)throw std::logic_error("nested asset request must use a separate lane");
    if(async&&!s.pool)s.pool=std::make_unique<Impl::Pool>(Impl::Pool::Policy{
        s.limits.workers,{s.limits.workers,std::max(1u,s.limits.workers/2)},{0,0,0,1},s.limits.queue});
    auto entry=std::make_shared<Impl::Entry>(type);
    auto run=[this,&s,key,entry,loader=std::move(loader)]() mutable {
        Impl::Retired retired;
        try {
            auto value=[&]{Guard mark(this);return loader();}();
            std::lock_guard guard(s.mutex);
            auto it=s.slots.find(key);
            if(it!=s.slots.end()&&it->second==entry) {
                if(!value.bytes||value.bytes>s.limits.bytes) {
                    ++s.stats.bypassed;
                    s.slots.erase(it);
                } else {
                    s.evict(s.limits.bytes-value.bytes,s.limits.entries-1,retired);
                    s.lru.push_front(key);
                    entry->position=s.lru.begin();
                    entry->bytes=value.bytes;
                    entry->ready=true;
                    s.stats.bytes+=value.bytes;
                    s.stats.peakBytes=std::max(s.stats.peakBytes,s.stats.bytes);
                }
            }
            --s.stats.pending;
            entry->promise.set_value(std::move(value.payload));
        } catch(...) {
            std::lock_guard guard(s.mutex);
            auto it=s.slots.find(key);
            if(it!=s.slots.end()&&it->second==entry)s.slots.erase(it);
            --s.stats.pending;
            ++s.stats.failed;
            entry->promise.set_exception(std::current_exception());
        }
    };
    s.slots.emplace(key,entry);
    ++s.stats.pending;
    ++s.stats.misses;
    if(async) {
        try {
            if(s.pool->trySubmit(size_t(priority),std::move(run)).valid())return entry->future;
        } catch(...) {s.slots.erase(key);--s.stats.pending;throw;}
        s.slots.erase(key);
        --s.stats.pending;
        ++s.stats.rejected;
        return {};
    }
    lock.unlock();
    run();
    return entry->future;
}
}
