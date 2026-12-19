#pragma once
#include <atomic>
#include <cstddef>
#include <memory_resource>
#include <stdexcept>

namespace vsgraysim::core {

// Allocation domains may share this resource when their upstream is thread
// safe. Account requested CPU bytes only, never driver or allocator overhead.
class BudgetResource final : public std::pmr::memory_resource {
public:
    explicit BudgetResource(std::size_t limit,std::pmr::memory_resource* upstream=std::pmr::new_delete_resource())
        :limit_(limit),upstream_(upstream) {
        if(!upstream_)throw std::invalid_argument("missing memory resource");
    }
    std::size_t used() const noexcept {return used_.load(std::memory_order_relaxed);}
    std::size_t peak() const noexcept {return peak_.load(std::memory_order_relaxed);}
    std::size_t limit() const noexcept {return limit_;}
private:
    void* do_allocate(std::size_t n,std::size_t align) override {
        auto before=used();
        do {
            if(n>limit_-before)throw std::bad_alloc();
        } while(!used_.compare_exchange_weak(before,before+n,std::memory_order_relaxed));
        void* allocation;
        try {allocation=upstream_->allocate(n,align);}
        catch(...) {used_.fetch_sub(n,std::memory_order_relaxed);throw;}
        auto high=peak();
        while(high<before+n&&!peak_.compare_exchange_weak(high,before+n,std::memory_order_relaxed)) {}
        return allocation;
    }
    void do_deallocate(void* p,std::size_t n,std::size_t align) override {
        upstream_->deallocate(p,n,align);
        used_.fetch_sub(n,std::memory_order_relaxed);
    }
    bool do_is_equal(const std::pmr::memory_resource& r) const noexcept override {return this==&r;}
    const std::size_t limit_;
    std::pmr::memory_resource* const upstream_;
    std::atomic_size_t used_{0},peak_{0};
};

// Per-owner, short-lived storage. Destroy all PMR containers before reset.
// An embedded buffer serves normal frames without atomics or heap calls.
template<std::size_t Bytes>
class ScratchArena {
    static_assert(Bytes>0);
    alignas(std::max_align_t) std::byte local_[Bytes];
    std::pmr::monotonic_buffer_resource arena_;
public:
    explicit ScratchArena(std::pmr::memory_resource* overflow=std::pmr::new_delete_resource())
        :arena_(local_,Bytes,overflow?overflow:throw std::invalid_argument("missing overflow resource")) {}
    std::pmr::memory_resource* resource() noexcept {return &arena_;}
    void reset() noexcept {arena_.release();}
};
}
