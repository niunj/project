#include <vsgraysim/task_runtime/TaskGraph.h>
#include <vsgraysim/task_runtime/TaskLifecycle.h>
#include <vsgraysim/task_runtime/MeasurementPlan.h>
#include <vsgraysim/task_runtime/InstanceTasks.h>
#include <vsgraysim/core/Memory.h>
#include <atomic>
#include <stdexcept>
#include <vector>

using namespace vsgraysim::tasks;
void check(bool ok){if(!ok)throw std::runtime_error("task contract");}

int main() {
    std::vector<MeasurementStream> streams={{3,"IR",6},{1,"VIS",4},{7,"Radar",10}};
    auto plan=measurementPlan(streams,2);
    check(plan.size()==2 && plan[0].ids==std::vector<uint32_t>{7} &&
          plan[1].ids==std::vector<uint32_t>({1,3}) && plan[1].load==10);
    std::reverse(streams.begin(),streams.end());
    check(measurementPlan(streams,2)[1].ids==plan[1].ids);
    check(measurementPlan(streams,4).size()==3);
    streams.push_back(streams.front());
    try {measurementPlan(streams,3);check(false);}catch(const std::invalid_argument&){}
    for(double hz:{25.,30.,60.,80.,100.,1./.37}) {
        const Cadence clock(hz);
        uint64_t total=0;
        for(int64_t k=0;k<50000;++k)clock.visit(k*20000000,(k+1)*20000000,[&](auto index,auto start,auto end){
            check(index==++total && start==clock.at(index-1) && end==clock.at(index));
            check(end>k*20000000 && end<=(k+1)*20000000);
        });
        check(total==uint64_t(1000*hz));
        clock.visit(clock.at(90000000),clock.at(90000001),[&](auto n,auto,auto){check(n==90000001);++total;});
        check(total==uint64_t(1000*hz)+1);
    }
    TaskLifecycle device;
    check(!device.needed(false)&&device.needed(true));
    device.apply("require","recording/log1",13);
    device.apply("require","automation/probe",13);
    device.apply("release","recording/log1",14);
    check(device.needed(false)&&device.consumers.size()==1);
    device.apply("stop","",15);
    check(!device.needed(true));
    device.apply("auto","",16);
    check(device.needed(false));
    device.apply("release","automation/probe",16);
    check(!device.needed(false)&&device.changedAt==16);
    try{device.apply("require","unknown/foo",17);check(false);}catch(const std::invalid_argument&){}
    RetryWindow retries;
    auto now=RetryWindow::Clock::now();
    for(int i=0;i<4;++i){retries.failed(now);check(!retries.allowed(now));now+=std::chrono::seconds(3);}
    check(retries.locked()&&!retries.allowed(now));
    retries.reset();check(retries.allowed(now)&&retries.failures==4);
    InstanceTasks instance(1);
    instance.beginWorldStep(21);
    auto noop=[](size_t){};
    try{instance.run(Stage::Publication,1,noop);check(false);}catch(const std::logic_error&){}
    instance.run(Stage::Motion,0,noop);
    instance.run(Stage::Environment,0,noop);
    instance.run(Stage::Physics,1,noop);
    try{instance.requireSnapshot(22);check(false);}catch(const std::logic_error&){}
    instance.run(Stage::Publication,1,noop);
    instance.requireSnapshot(22);
    try{instance.requireSnapshot(21);check(false);}catch(const std::logic_error&){}
    try{instance.run(Stage::Publication,1,noop);check(false);}catch(const std::logic_error&){}

    instance.beginStep();
    std::vector<int> predicted(10);
    instance.run(Stage::Motion,predicted.size(),[&](size_t i){predicted[i]=int(i+1);});
    instance.run(Stage::Environment,predicted.size(),[&](size_t i){predicted[i]*=2;});
    check(instance.report(Stage::Motion).lanes==2 && predicted.back()==20);
    try {instance.run(Stage::Physics,2,[](auto){});check(false);}catch(const std::logic_error&){}
    instance.beginStep();
    check(!instance.report(Stage::Motion).items);
    try {instance.run(Stage::Motion,3,[](auto i){if(i==2)throw std::domain_error("bad prediction");});check(false);}
    catch(const std::domain_error&){}
    check(!instance.report(Stage::Motion).items);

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
