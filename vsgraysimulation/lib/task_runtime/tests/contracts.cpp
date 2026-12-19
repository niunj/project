#include <vsgraysim/task_runtime/TaskGraph.h>
#include <vsgraysim/core/Memory.h>
#include <atomic>
#include <stdexcept>
#include <vector>

using namespace vsgraysim::tasks;
void check(bool ok){if(!ok)throw std::runtime_error("task contract");}

int main() {
    TaskExecutor<2> single({1,{1,1},{0,1},1});
    check(single.submit(0,[&]{return single.submit(1,[]{return 3;}).get();}).get()==3);
    std::promise<void> started,release;
    auto resumed=release.get_future();
    auto first=single.submit(0,[&]{started.set_value();resumed.wait();});
    started.get_future().wait();
    auto queued=single.trySubmit(1,[]{return 42;});
    auto refused=single.trySubmit(0,[]{return 43;});
    release.set_value();
    first.get();
    check(!refused.valid()&&queued.get()==42);

    std::vector<int> order;
    TaskGraph graph;
    auto a=graph.add({1,1,40},{},[&](const auto&){order.push_back(1);});
    auto b=graph.add({0,2,64},{},[&](const auto&){order.push_back(2);});
    graph.add({1,3,16},{a,b},[&](const auto&){order.push_back(3);});
    try {graph.add({},{a,a},[](const auto&){});check(false);}
    catch(const std::invalid_argument&) {}
    try {graph.run(single,{1,63});check(false);}
    catch(const std::invalid_argument&) {}
    check(order.empty());
    auto report=single.submit(1,[&]{return graph.run(single);}).get();
    check(report.completed==3&&report.skipped==0&&order==std::vector<int>({2,1,3}));
    TaskExecutor<2> pool({2,{2,2},{0,1},8});
    order.clear();
    report=graph.run(pool,{2,64});
    check(report.peakBytes==64&&report.peakInFlight==1&&order==std::vector<int>({2,1,3}));

    TaskGraph stoppable;
    auto root=stoppable.add({}, {},[](const auto& c){c.cancel();});
    stoppable.add({}, {root},[](const auto&){check(false);});
    report=stoppable.run(pool);
    check(report.completed==1&&report.skipped==1);
    Cancellation stop;
    stop.cancel();
    check(stoppable.run(pool,{},stop).skipped==2);

    // The caller must regain ownership only after the sibling releases its storage.
    std::promise<void> entered;
    auto ready=entered.get_future();
    bool joined=false;
    TaskGraph failing;
    failing.add({}, {},[&](const auto& c){
        entered.set_value();
        while(!c.cancelled())std::this_thread::yield();
        joined=true;
    });
    failing.add({}, {},[&](const auto&){ready.wait();throw std::domain_error("failed");});
    try {failing.run(pool);check(false);}catch(const std::domain_error&) {}
    check(joined);

    vsgraysim::core::BudgetResource memory(3*128);
    std::atomic<unsigned> processed{0};
    pool.parallelFor(0,999,[&](auto start,auto end){
        for(auto i=start;i<end;++i) {
            auto* p=memory.allocate(128);
            ++processed;
            memory.deallocate(p,128);
        }
    });
    check(processed==999&&memory.used()==0&&memory.peak()<=memory.limit());
}
