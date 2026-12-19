#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <stdexcept>
#include <tuple>
#include <typeindex>
#include <utility>

namespace vsgraysim::asset {
enum class Kind : uint8_t { Voxel,Terrain,Model,Texture };
enum class Priority : uint8_t { Visible,Prefetch };
struct Key {
    Kind kind;
    std::string source,version,variant;
    uint64_t chunk=0;
    bool operator==(const Key& other) const noexcept {
        return std::tie(kind,source,version,variant,chunk)==
               std::tie(other.kind,other.source,other.version,other.variant,other.chunk);
    }
};
struct Limits {
    size_t bytes=96u<<20, entries=4096, queue=64;
    unsigned workers=2;
};
struct Stats {
    size_t bytes=0,peakBytes=0,entries=0,pending=0;
    uint64_t hits=0,misses=0,joined=0,evicted=0,failed=0,rejected=0,bypassed=0;
};

// A ticket pins an immutable generation even if the cache evicts it.
// Dropping a ticket does not cancel work shared by other consumers.
template<class T> class Ticket {
    friend class Cache;
    std::shared_future<std::shared_ptr<const void>> future_;
public:
    bool valid() const noexcept {return future_.valid();}
    bool ready() const {return valid()&&future_.wait_for(std::chrono::seconds(0))==std::future_status::ready;}
    std::shared_ptr<const T> get() const {return std::static_pointer_cast<const T>(future_.get());}
};

class Cache {
public:
    explicit Cache(Limits limits={});
    ~Cache();
    Cache(const Cache&)=delete;
    Cache& operator=(const Cache&)=delete;
    static Cache& shared();
    Stats stats() const;
    void trim(size_t targetBytes);
    // Invalidate all representations and pending admissions of this source.
    // Already issued tickets keep their own result.
    void invalidate(Kind,const std::string& source);

    // For owners already on a loading lane. The first owner decodes inline.
    template<class T,class F,class Weigh>
    std::shared_ptr<const T> load(Key key,F loader,Weigh weigh) {
        return start<T>(std::move(key),std::move(loader),std::move(weigh),false,Priority::Visible).get();
    }
    // Never runs inline. An invalid ticket means the bounded queue is full.
    template<class T,class F,class Weigh>
    Ticket<T> request(Key key,F loader,Weigh weigh,Priority priority=Priority::Visible) {
        return start<T>(std::move(key),std::move(loader),std::move(weigh),true,priority);
    }
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    struct Value {std::shared_ptr<const void> payload;size_t bytes;};
    std::shared_future<std::shared_ptr<const void>> acquire(Key,std::type_index,
        std::function<Value()>,bool,Priority);
    template<class T,class F,class Weigh>
    Ticket<T> start(Key key,F loader,Weigh weigh,bool async,Priority priority) {
        Ticket<T> ticket;
        ticket.future_=acquire(std::move(key),typeid(T),
            [loader=std::move(loader),weigh=std::move(weigh)]() mutable {
                std::shared_ptr<const T> payload=loader();
                if(!payload)throw std::runtime_error("empty asset result");
                const size_t bytes=weigh(*payload);
                return Value{std::move(payload),bytes};
            },async,priority);
        return ticket;
    }
};
}
