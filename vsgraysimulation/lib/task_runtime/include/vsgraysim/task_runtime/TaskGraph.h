#pragma once
#include <vsgraysim/task_runtime/TaskExecutor.h>
#include <vsgraysim/core/Diagnostics.h>
#include <atomic>
#include <functional>
#include <initializer_list>
#include <memory>


namespace vsgraysim::tasks {

class Cancellation {
    std::shared_ptr<std::atomic_bool> flag_=std::make_shared<std::atomic_bool>(false);
public:
    void cancel() const noexcept {flag_->store(true,std::memory_order_release);}
    bool cancelled() const noexcept {return flag_->load(std::memory_order_acquire);}
};

// Build in dependency order, then reuse the immutable topology. The owner
// drives admission. Only ready tasks enter the pool; no worker waits for a
// predecessor. Dependencies are also publication fences for CPU results.
class TaskGraph {
public:
    using Id=std::size_t;
    using Work=std::function<void(const Cancellation&)>;
    struct Options {
        std::size_t lane=0;
        int priority=0;
        std::size_t scratchBytes=0;
    };
    struct Budget {
        std::size_t concurrency=std::numeric_limits<std::size_t>::max();
        std::size_t scratchBytes=std::numeric_limits<std::size_t>::max();
    };
    struct Report {
        std::size_t completed=0,skipped=0,peakBytes=0,peakInFlight=0;
        double elapsedMs=0.;
    };
    Id add(Options options,std::initializer_list<Id> inputs,Work work) {
        const auto id=nodes_.size();
        if(!work)throw std::invalid_argument("empty task");
        for(auto it=inputs.begin();it!=inputs.end();++it) {
            if(*it>=id||std::find(inputs.begin(),it,*it)!=it)
                throw std::invalid_argument("invalid or duplicate dependency");
            auto& children=nodes_[*it].children;
            if(children.size()==children.capacity())children.reserve(2*children.size()+1);
        }
        nodes_.push_back({options,inputs.size(),std::move(work),{}});
        for(auto input:inputs)nodes_[input].children.push_back(id);
        return id;
    }

    template<std::size_t N>
    Report run(TaskExecutor<N>& executor,Budget budget={},Cancellation cancel={}) const {
        core::Stopwatch timer;
        if(!budget.concurrency)throw std::invalid_argument("zero task concurrency");
        const auto capacity=std::min<std::size_t>(executor.concurrency(),budget.concurrency);
        struct Pending {
            std::size_t left{};
            std::future<void> job;
            bool ran=false;
        };
        std::vector<Pending> pending(nodes_.size());
        auto lower=[this](Id a,Id b) {
            const auto pa=nodes_[a].options.priority,pb=nodes_[b].options.priority;
            return pa==pb?a>b:pa<pb;
        };
        std::vector<Id> ready,completed;
        ready.reserve(nodes_.size());
        completed.reserve(nodes_.size());
        for(Id i=0;i<nodes_.size();++i) {
            const auto& n=nodes_[i];
            if(n.options.lane>=N||n.options.scratchBytes>budget.scratchBytes)
                throw std::invalid_argument("task exceeds lane or scratch budget");
            pending[i].left=n.inputs;
            if(!n.inputs)ready.push_back(i);
        }
        std::make_heap(ready.begin(),ready.end(),lower);
        std::mutex mutex;
        std::condition_variable done;
        Report report;
        std::size_t used=0,active=0;
        std::exception_ptr failure;
        while(active||(!ready.empty()&&!cancel.cancelled())) {
            while(!ready.empty()&&active<capacity&&!cancel.cancelled()) {
                const Id i=ready.front();
                const auto& node=nodes_[i];
                if(node.options.scratchBytes>budget.scratchBytes-used)break;
                std::pop_heap(ready.begin(),ready.end(),lower);
                ready.pop_back();
                try {
                    pending[i].job=executor.submit(node.options.lane,[&,i] {
                        std::exception_ptr error;
                        if(!cancel.cancelled()) {
                            try {nodes_[i].work(cancel);pending[i].ran=true;}
                            catch(...) {error=std::current_exception();cancel.cancel();}
                        }
                        {std::lock_guard guard(mutex);completed.push_back(i);}
                        done.notify_one();
                        if(error)std::rethrow_exception(error);
                    });
                } catch(...) {failure=std::current_exception();cancel.cancel();break;}
                used+=node.options.scratchBytes;
                report.peakBytes=std::max(report.peakBytes,used);
                report.peakInFlight=std::max(report.peakInFlight,++active);
            }
            if(!active)break;
            std::unique_lock lock(mutex);
            done.wait(lock,[&]{return !completed.empty();});
            const Id i=completed.back();
            completed.pop_back();
            lock.unlock();
            try {pending[i].job.get();}catch(...) {if(!failure)failure=std::current_exception();}
            --active;
            used-=nodes_[i].options.scratchBytes;
            if(!pending[i].ran)continue;
            ++report.completed;
            for(Id child:nodes_[i].children)if(!--pending[child].left) {
                ready.push_back(child);
                std::push_heap(ready.begin(),ready.end(),lower);
            }
        }
        if(failure)std::rethrow_exception(failure);
        report.skipped=nodes_.size()-report.completed;
        report.elapsedMs=timer.milliseconds();
        return report;
    }
private:
    struct Node {
        Options options;
        std::size_t inputs;
        Work work;
        std::vector<Id> children;
    };
    std::vector<Node> nodes_;
};
}
