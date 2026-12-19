#include <vsgraysim/scheduling/ResourceScheduler.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <dlfcn.h>
#include <fstream>
#include <limits>
#include <thread>
#include <unistd.h>

namespace vsgraysim::scheduling {
namespace {
// Optional telemetry only. Never infer per-process usage from device totals.
// When multiple adapters exist we cannot assume Vulkan's ordinal matches NVML.
struct Adapter {
    void* lib=dlopen("libnvidia-ml.so.1",RTLD_LAZY|RTLD_LOCAL);
    void* device=nullptr;
    bool initialized=false;
    struct Memory {unsigned long long total,free,used;};
    struct Busy {unsigned gpu,memory;};
    struct Info {unsigned pid;unsigned long long bytes;unsigned gpuInstance,computeInstance;};
    template<class... T> int call(const char* symbol,T... args) {
        using Fn=int(*)(T...);
        auto fn=reinterpret_cast<Fn>(dlsym(lib,symbol));
        return fn?fn(args...):-1;
    }
    Adapter(){
        if(!lib||call("nvmlInit_v2"))return;
        initialized=true;
        unsigned count=0;
        if(call("nvmlDeviceGetCount_v2",&count)||count!=1)return;
        if(call("nvmlDeviceGetHandleByIndex_v2",0u,&device))device=nullptr;
    }
    ~Adapter(){if(initialized)call("nvmlShutdown");if(lib)dlclose(lib);}
    void read(Pressure& out) {
        if(!device)return;
        Memory mem{};
        if(!call("nvmlDeviceGetMemoryInfo",device,&mem)){
            out.deviceMiB=mem.total>>20;out.freeGpuMiB=mem.free>>20;
        }
        Busy busy{};
        if(!call("nvmlDeviceGetUtilizationRates",device,&busy))out.gpuBusy=int(busy.gpu);
        for(auto name:{"nvmlDeviceGetGraphicsRunningProcesses_v2","nvmlDeviceGetComputeRunningProcesses_v2"}){
            Info info[128]{};
            unsigned count=128;
            if(call(name,device,&count,info)||count>128)continue;
            for(unsigned i=0;i<count;++i)if(info[i].bytes!=~0ull){
                auto& resident=out.gpuByPid[int(info[i].pid)];
                resident=std::max<uint64_t>(resident,info[i].bytes);
            }
        }
    }
};
Pressure localPressure(){
    Pressure out;
    std::ifstream file("/proc/meminfo");
    std::string name;
    while(file>>name){
        if(name=="MemAvailable:"){file>>out.availableMiB;out.availableMiB/=1024;break;}
        std::getline(file,name);
    }
    static Adapter adapter;
    adapter.read(out);
    return out;
}
}
void Lease::observeFrame(double ms,Clock::time_point now){
    if(std::isfinite(ms)&&ms>0&&ms<=500.)gpuMs=gpuMs?.8*gpuMs+.2*ms:ms;
    lastActivity=now;loading=false;
}
Limits ResourceScheduler::localLimits(unsigned worlds,unsigned loading){
    const auto base=process::NodeBudget::hostCapacity();
    const auto gpu=localPressure().deviceMiB;
    Limits out;
    out.sharedNode=true;
    out.total={base.cpu,base.ramMiB,gpu?std::min(base.gpuMiB,gpu-gpu/8):base.gpuMiB};
    out.workers[0]=worlds;out.loadingWorlds=std::min(worlds,loading);
    return out;
}
ResourceScheduler::ResourceScheduler(Limits limits):limits_(limits){}
Cost ResourceScheduler::reserved() const {
    Cost used{0,0,0};
    for(auto& weak:leases_)if(auto entry=weak.lock()){
        used.cpu+=entry->cost.cpu;used.ramMiB+=entry->cost.ramMiB;used.gpuMiB+=entry->cost.gpuMiB;
    }
    return used;
}
Ticket ResourceScheduler::request(Role role,Cost cost){
    auto defer=[this](const char* why)->Ticket{++deferred_;reason_=why;return {};};
    unsigned active=0,loading=0;
    leases_.erase(std::remove_if(leases_.begin(),leases_.end(),[](auto& w){return w.expired();}),leases_.end());
    for(auto& weak:leases_)if(auto entry=weak.lock();entry&&entry->role==role){
        ++active;if(entry->loading)++loading;
    }
    if(active>=limits_.workers.at(unsigned(role)))return defer("worker_limit");
    if(role==Role::World&&loading>=limits_.loadingWorlds)return defer("loading_limit");
    const auto used=reserved();
    const auto total=limits_.total;
    if(!cost.cpu||cost.cpu>total.cpu-used.cpu)return defer("cpu_slots");
    if(cost.ramMiB>total.ramMiB-used.ramMiB||
       (pressure_.availableMiB&&cost.ramMiB+256>pressure_.availableMiB))return defer("memory");
    if(cost.gpuMiB>total.gpuMiB-used.gpuMiB||
       (cost.gpuMiB&&pressure_.deviceMiB&&cost.gpuMiB+128>pressure_.freeGpuMiB))return defer("device_memory");
    auto ticket=Ticket(new Lease(role,cost));
    if(limits_.sharedNode){
        ticket->reservation=process::NodeBudget({total.cpu,total.ramMiB,total.gpuMiB}).reserve({cost.cpu,cost.ramMiB,cost.gpuMiB});
        if(!ticket->reservation)return defer("host_capacity");
    }
    leases_.push_back(ticket);reason_.clear();
    return ticket;
}
process::Resources ResourceScheduler::nodeUsage() const {
    if(limits_.sharedNode)return process::NodeBudget({}).used();
    auto sum=reserved();
    return {sum.cpu,sum.ramMiB,sum.gpuMiB};
}
void ResourceScheduler::sample(){
    auto now=Clock::now();
    if(now<next_)return;
    next_=now+std::chrono::milliseconds(500);
    auto p=localPressure();
    std::ifstream stat("/proc/stat");
    std::string cpu;
    uint64_t user,nice,system,idle,io,irq,soft,steal;
    if(stat>>cpu>>user>>nice>>system>>idle>>io>>irq>>soft>>steal){
        const auto total=user+nice+system+idle+io+irq+soft+steal;
        if(previousCpu_&&total>previousCpu_&&idle+io>=previousIdle_)
            p.cpuBusy=std::clamp(100.-100.*(idle+io-previousIdle_)/(total-previousCpu_),0.,100.);
        previousCpu_=total;previousIdle_=idle+io;
    }
    for(auto& weak:leases_)if(auto t=weak.lock())t->usage=t->monitor.sample(t->pid);
    balance(p,now);
}
void ResourceScheduler::balance(const Pressure& p,Clock::time_point now){
    pressure_=p;
    // A parked renderer still consumes its memory reservation, but consumes
    // no frame slice. Distribute GPU time, never change a simulation step.
    double weights=0;
    auto weight=[now](const Lease& t){
        if(t.parked||t.role==Role::World||t.role==Role::Asset||t.role==Role::GpuOwner)return 0.;
        if(t.loading||now-t.lastActivity>std::chrono::seconds(2))return .25;
        return t.role==Role::Render?1.:.6;
    };
    for(auto& weak:leases_)if(auto t=weak.lock())weights+=weight(*t);
    const bool critical=(p.deviceMiB&&p.freeGpuMiB<p.deviceMiB/10)||
                        (p.availableMiB&&p.availableMiB<768);
    const bool busy=p.cpuBusy>88||p.gpuBusy>=90;
    for(auto& weak:leases_)if(auto t=weak.lock()){
        t->gpuBytes.reset();
        if(auto it=p.gpuByPid.find(t->pid);it!=p.gpuByPid.end())t->gpuBytes=it->second;
        const double w=weight(*t);
        if(!w)continue;
        // GPU timestamps already include contention. Bound the adjustment
        // and use hysteresis to avoid rewriting every request each poll.
        double demand=std::max(16.,t->gpuMs)*std::sqrt(weights/w);
        int target=critical?125:busy?std::clamp(int(std::ceil(demand)),40,100):weights>2?65:33;
        if(std::abs(target-t->frameMs)>=6||target==33)t->frameMs=target;
    }
}
}
