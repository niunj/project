#pragma once

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <future>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace vsgraysim::tasks {

// CPU work only. A policy defines lane concurrency and weighted round robin.
// Independent owners keep their own lifetime, queue pressure and worker budget.
template<std::size_t Lanes>
class TaskExecutor {
    static_assert(Lanes>0);
    using Job=std::packaged_task<void()>;
    struct Lane {
        std::deque<Job> jobs;
        std::size_t active=0;
    };
public:
    struct Policy {
        unsigned workers;
        std::array<unsigned,Lanes> limits;
        std::vector<std::size_t> order;
        std::size_t capacity=std::numeric_limits<std::size_t>::max();
    };

    explicit TaskExecutor(Policy policy):policy_(std::move(policy)) {
        if(!policy_.workers||!policy_.capacity)throw std::invalid_argument("empty task executor");
        std::array<bool,Lanes> seen{};
        for(auto lane:policy_.order) {
            if(lane>=Lanes)throw std::invalid_argument("invalid task priority");
            seen[lane]=true;
        }
        for(std::size_t i=0;i<Lanes;++i)
            if(!seen[i]||!policy_.limits[i])throw std::invalid_argument("unreachable task lane");
        try {
            workers_.reserve(policy_.workers);
            for(unsigned i=0;i<policy_.workers;++i)workers_.emplace_back([this]{run();});
        } catch(...) { drain();throw; }
    }
    TaskExecutor(const TaskExecutor&)=delete;
    TaskExecutor& operator=(const TaskExecutor&)=delete;
    ~TaskExecutor(){drain();}
    unsigned concurrency() const noexcept {return policy_.workers;}

    // Nested joins must work even with one worker. Producers provide back
    // pressure for synchronous tasks when the render queue reaches capacity.
    template<class F> auto submit(std::size_t lane,F&& fn) {
        return enqueue<false>(lane,std::forward<F>(fn));
    }

    // Streaming never performs I/O inline. A rejected future is invalid.
    template<class F> auto trySubmit(std::size_t lane,F&& fn) {
        return enqueue<true>(lane,std::forward<F>(fn));
    }

    template<class F> void parallelFor(std::size_t lane,std::size_t count,F fn) {
        if(!count)return;
        if(lane>=Lanes)throw std::invalid_argument("invalid task lane");
        if(count==1) {fn(0,1);return;}
        const auto slices=std::min(count,std::size_t(concurrency())+1);
        // Keep the common render batch on the caller's stack. Each worker
        // still owns its future until every borrowed range has been joined.
        std::array<std::future<void>,8> local;
        std::vector<std::future<void>> overflow;
        if(slices-1>local.size())overflow.resize(slices-1);
        auto* jobs=overflow.empty()?local.data():overflow.data();
        std::size_t submitted=0;
        std::exception_ptr failure;
        try {
            for(std::size_t i=1;i<slices;++i)
                jobs[submitted++]=submit(lane,[&,i]{fn(count*i/slices,count*(i+1)/slices);});
            fn(0,count/slices);
        } catch(...) {failure=std::current_exception();}
        // No callback may outlive a borrowed span, including on failure.
        for(std::size_t i=0;i<submitted;++i)try {jobs[i].get();}catch(...) {if(!failure)failure=std::current_exception();}
        if(failure)std::rethrow_exception(failure);
    }
private:
    template<bool Deferred,class F> auto enqueue(std::size_t lane,F&& fn) {
        if(lane>=Lanes)throw std::invalid_argument("invalid task lane");
        using Result=std::invoke_result_t<std::decay_t<F>&>;
        std::packaged_task<Result()> task(std::forward<F>(fn));
        auto result=task.get_future();
        if(!Deferred&&current_==this) {task();return result;}
        std::unique_lock lock(mutex_);
        if(Deferred&&(closing_||queued_>=policy_.capacity))return std::future<Result>{};
        if(closing_)throw std::logic_error("executor is draining");
        if(queued_>=policy_.capacity) {
            lock.unlock();
            task();
        } else {
            lanes_[lane].jobs.emplace_back(std::move(task));
            ++queued_;
            lock.unlock();
            ready_.notify_one();
        }
        return result;
    }
    void drain() {
        {std::lock_guard lock(mutex_);closing_=true;}
        ready_.notify_all();
        for(auto& worker:workers_)worker.join();
    }
    std::size_t available() const {
        if(queued_)for(std::size_t n=0;n<policy_.order.size();++n) {
            const auto index=(cursor_+n)%policy_.order.size();
            const auto lane=policy_.order[index];
            if(!lanes_[lane].jobs.empty()&&lanes_[lane].active<policy_.limits[lane])return index;
        }
        return policy_.order.size();
    }
    void run() {
        current_=this;
        for(;;) {
            std::unique_lock lock(mutex_);
            std::size_t index;
            ready_.wait(lock,[&]{
                index=available();
                return index<policy_.order.size()||(closing_&&!queued_);
            });
            if(!queued_)return;
            cursor_=(index+1)%policy_.order.size();
            auto& lane=lanes_[policy_.order[index]];
            auto job=std::move(lane.jobs.front());
            lane.jobs.pop_front();
            --queued_;
            ++lane.active;
            lock.unlock();
            job();
            lock.lock();
            --lane.active;
            const bool wake=!lane.jobs.empty();
            const bool done=closing_&&!queued_;
            lock.unlock();
            if(done)ready_.notify_all();
            else if(wake)ready_.notify_one();
        }
    }
    inline static thread_local TaskExecutor* current_=nullptr;
    const Policy policy_;
    std::vector<std::thread> workers_;
    std::array<Lane,Lanes> lanes_;
    std::mutex mutex_;
    std::condition_variable ready_;
    std::size_t cursor_=0,queued_=0;
    bool closing_=false;
};
}
