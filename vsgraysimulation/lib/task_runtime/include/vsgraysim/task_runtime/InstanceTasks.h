#pragma once
#include <vsgraysim/core/Time.h>
#include <vsgraysim/task_runtime/TaskExecutor.h>
#include <chrono>
#include <memory>

namespace vsgraysim::tasks {

// Closed-right event windows (previous, current]. Indexed from epoch, so
// seeking a checkpoint does not require replaying deadlines since t=0.
class Cadence {
    core::PeriodicTimeline timeline_;
    uint64_t through(core::TimePoint t) const {
        if(t<0)throw std::invalid_argument("negative sample time");
        auto index=uint64_t((long double)t/core::nanosecondsPerSecond/timeline_.periodSeconds());
        while(index && timeline_.at(index)>t)--index;
        while(timeline_.at(index+1)<=t)++index;
        return index;
    }
public:
    explicit Cadence(double hz):timeline_(core::PeriodicTimeline::fromHz(hz)){}
    explicit Cadence(core::PeriodicTimeline timeline):timeline_(timeline){}
    bool due(core::TimePoint previous,core::TimePoint current)const {
        if(current<previous)throw std::invalid_argument("backwards sample interval");
        return through(previous)!=through(current);
    }
    core::TimePoint at(uint64_t index) const {return timeline_.at(index);}
    template<class F> void visit(core::TimePoint previous,core::TimePoint current,F emit) const {
        if(current<previous)throw std::invalid_argument("backwards sample interval");
        const auto end=through(current);
        for(auto i=through(previous)+1;i<=end;++i) emit(i,at(i-1),at(i));
    }
};

enum class Stage : size_t {Motion,Environment,Physics,Publication,Equipment,Count};
struct StageReport {size_t items=0,lanes=0; double elapsedMs=0;};

// One bounded executor shared by the CPU stages of a world. Each stage
// joins before the next one. Only the caller commits results to the world.
class InstanceTasks {
    using Executor=TaskExecutor<1>;
    unsigned helpers_;
    std::unique_ptr<Executor> pool_;
    std::array<StageReport,size_t(Stage::Count)> reports_{};
    std::thread::id owner_;
    std::array<bool,size_t(Stage::Count)> done_{};
    bool authoritative_=false;
    uint64_t expectedTick_=0;
    void checkDependencies(Stage key) const {
        if(!authoritative_)return;
        const auto index=size_t(key);
        if(index && !done_.at(index-1))throw std::logic_error("world task dependency missing");
        if(done_.at(index)&&key!=Stage::Equipment)throw std::logic_error("duplicate world stage");
    }
public:
    explicit InstanceTasks(unsigned helpers=2):helpers_(helpers) {
        if(helpers>8)throw std::invalid_argument("instance helper limit is 0..8");
    }
    void beginStep() {
        if(owner_==std::thread::id{})owner_=std::this_thread::get_id();
        if(owner_!=std::this_thread::get_id())throw std::logic_error("wrong instance owner");
        reports_={};
        done_={};
        authoritative_=false;
    }
    // Standalone sensor executors use beginStep(). The authoritative owner
    // additionally enforces motion -> environment -> physics -> publication.
    void beginWorldStep(uint64_t previous) {
        beginStep();
        authoritative_=true;
        expectedTick_=previous+1;
    }
    void requireSnapshot(uint64_t actual)const {
        if(!authoritative_||actual!=expectedTick_||!done_[size_t(Stage::Publication)])
            throw std::logic_error("measurement requires this step's published snapshot");
    }
    StageReport report(Stage key)const {return reports_.at(size_t(key));}
    template<class F> void run(Stage key,size_t count,F work) {
        if(owner_!=std::this_thread::get_id())throw std::logic_error("wrong instance owner");
        checkDependencies(key);
        if(!count){
            if(authoritative_&&(key==Stage::Physics||key==Stage::Publication))
                throw std::logic_error("empty authoritative stage");
            done_.at(size_t(key))=true;
            return;
        }
        const auto begin=std::chrono::steady_clock::now();
        auto execute=[&](size_t start,size_t end){for(auto i=start;i<end;++i)work(i);};
        if((key==Stage::Physics||key==Stage::Publication)&&count!=1)
            throw std::logic_error("multiple authoritative writers");
        if(count>1 && helpers_) {
            if(!pool_)pool_=std::make_unique<Executor>(Executor::Policy{helpers_,{helpers_},{0},helpers_});
            pool_->parallelFor(0,count,execute);
        } else execute(0,count);
        done_.at(size_t(key))=true;
        auto& r=reports_.at(size_t(key));
        r.items+=count;
        r.lanes=std::max(r.lanes,std::min(count,size_t(helpers_)+1));
        r.elapsedMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
    }
};
}
