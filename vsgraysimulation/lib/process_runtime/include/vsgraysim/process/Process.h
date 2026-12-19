#pragma once
#include <vsgraysim/process/NodeBudget.h>
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace vsgraysim::process {
using Clock=std::chrono::steady_clock;
struct Launch {
    std::string executable,workingDirectory,errorLog;
    std::vector<std::string> arguments;
    std::map<std::string,std::string> environment;
    bool captureOutput=false;
    Resources cost{};
    // Source descriptors are duplicated in order into child descriptors 3,4,...
    std::vector<int> pass;
};

// Single supervisor thread owns lifecycle operations. Only pipes may be used
// by a separate I/O thread, which must finish before stop or destruction.
class Child {
public:
    Child()=default;
    Child(const Child&)=delete;
    Child& operator=(const Child&)=delete;
    ~Child();
    void start(const Launch&);
    bool running();
    bool send(std::string_view record);
    int input() const noexcept {return in_;}
    int output() const noexcept {return out_;}
    int pid() const noexcept {return pid_;}
    int exitCode() const noexcept {return exit_;}
    int signal() const noexcept {return signal_;}
    uint64_t generation() const noexcept {return generation_;}
    void closeInput();
    void terminate();
    void kill();
    bool wait(int milliseconds);
    void stop(int graceMs=800);
private:
    std::shared_ptr<NodeBudget::Token> lease_;
    int pid_=0,in_=-1,out_=-1,exit_=-1,signal_=0;
    uint64_t generation_=0;
};

// Desktop handoff only. The application has its own session, no inherited
// control channel and outlives this supervisor. Never detach a managed job.
int openApplication(const std::string& path,const std::vector<std::string>& arguments);

// Retry only idempotent work or a host-confirmed checkpoint. Never replay a
// command whose acknowledgement was lost. Caller supplies the clock for tests.
class RestartPolicy {
public:
    explicit RestartPolicy(unsigned limit=2):limit_(limit){}
    bool fail(Clock::time_point now,bool recoverable);
    bool due(Clock::time_point now) const {return pending_&&now>=retry_;}
    bool pending() const {return pending_;}
    unsigned attempts() const {return attempts_;}
    void cancel(){pending_=false;}
    void reset(){cancel();attempts_=0;}
private:
    unsigned attempts_=0,limit_;
    bool pending_=false;
    Clock::time_point retry_{};
};

struct Usage {
    uint64_t rss=0,peakRss=0;
    unsigned threads=0;
    double cpuPercent=0; // one busy CPU = 100%
};
class Monitor {
public:
    Usage sample(int pid);
private:
    int lastPid_=0;
    uint64_t ticks_=0,start_=0;
    Clock::time_point at_{};
    Usage last_{};
};
}
