#pragma once
#include <vsgraysim/process/Process.h>
#include <array>
#include <memory>
#include <optional>

namespace vsgraysim::scheduling {
using process::Clock;
enum class Role:unsigned { World, Render, Measurement, Asset, GpuOwner };
struct Cost {unsigned cpu=1;uint64_t ramMiB=0,gpuMiB=0;};
struct Pressure {
    uint64_t availableMiB=0,deviceMiB=0,freeGpuMiB=0;
    int gpuBusy=-1;
    double cpuBusy=-1.;
    std::map<int,uint64_t> gpuByPid;
};
struct Limits {
    Cost total;
    std::array<unsigned,5> workers{4,6,3,4,3};
    unsigned loadingWorlds=1;
    bool sharedNode=false;
};
struct Lease {
    const Role role;
    const Cost cost;
    bool loading=true,parked=false;
    int pid=0;
    process::Usage usage{};
    std::optional<uint64_t> gpuBytes;
    double gpuMs=0;
    int frameMs=33;
    Clock::time_point lastActivity{};
    void observeFrame(double ms,Clock::time_point now=Clock::now());
private:
    friend class ResourceScheduler;
    Lease(Role r,Cost c):role(r),cost(c){}
    process::Monitor monitor;
    std::shared_ptr<process::NodeBudget::Token> reservation;
};
using Ticket=std::shared_ptr<Lease>;
// One coordinator per host. Calls are serialized by the owner event loop.
// Releasing the last ticket returns the reservation, including on exceptions.
class ResourceScheduler {
public:
    explicit ResourceScheduler(Limits);
    static Limits localLimits(unsigned worlds,unsigned loading);
    Ticket request(Role,Cost);
    void sample();
    void balance(const Pressure&,Clock::time_point);
    const Pressure& pressure() const {return pressure_;}
    const Limits& limits() const {return limits_;}
    Cost reserved() const;
    process::Resources nodeUsage() const;
    uint64_t deferred() const {return deferred_;}
    const std::string& reason() const {return reason_;}
private:
    Limits limits_;
    std::vector<std::weak_ptr<Lease>> leases_;
    Pressure pressure_;
    Clock::time_point next_{};
    uint64_t deferred_=0,previousCpu_=0,previousIdle_=0;
    std::string reason_;
};
}
