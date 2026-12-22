#pragma once
#include <chrono>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>

namespace vsgraysim::tasks {
// Policy belongs to a logical stream. Worker placement and UI leases are independent.
class TaskLifecycle {
public:
    enum class Mode {Automatic, Continuous, Stopped};
    Mode mode=Mode::Automatic;
    std::set<std::string> consumers;
    uint64_t revision=0, changedAt=0;
    const char* policy() const {
        return mode==Mode::Continuous?"continuous":mode==Mode::Stopped?"stopped":"auto";
    }
    bool needed(bool subscribed) const {
        return mode!=Mode::Stopped && (mode==Mode::Continuous || subscribed || !consumers.empty());
    }
    void apply(const std::string& action,const std::string& consumer,uint64_t tick) {
        if(action=="require"||action=="release"){
            const auto sep=consumer.find('/');
            const auto kind=consumer.substr(0,sep);
            if((kind!="automation"&&kind!="recording"&&kind!="platform"&&kind!="equipment")||
               sep==std::string::npos||sep+1>=consumer.size()||consumer.size()>80||
               consumer.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.",sep+1)!=std::string::npos)
                throw std::invalid_argument("invalid equipment task consumer");
            if(action=="require"){
                if(consumers.size()>=64&&!consumers.count(consumer))throw std::invalid_argument("consumer limit reached");
                if(!consumers.insert(consumer).second)return;
            } else if(!consumers.erase(consumer))return;
        } else {
            if(!consumer.empty())throw std::invalid_argument("unexpected consumer");
            if(action=="start"||action=="restart")mode=Mode::Continuous;
            else if(action=="auto")mode=Mode::Automatic;
            else if(action=="stop")mode=Mode::Stopped;
            else throw std::invalid_argument("unknown equipment task action");
        }
        changedAt=tick;
        ++revision;
    }
};

// A failed measurement group can retry independently. A stable period of
// actual completed work (not merely a successful launch) replenishes retries.
struct RetryWindow {
    using Clock=std::chrono::steady_clock;
    unsigned attempts=0;
    uint64_t failures=0;
    Clock::time_point retryAt{},healthySince{};
    bool locked()const{return attempts>3;}
    bool allowed(Clock::time_point now)const{return !locked()&&now>=retryAt;}
    void failed(Clock::time_point now){
        ++failures;
        if(attempts<4)++attempts;
        retryAt=now+std::chrono::milliseconds(250u<<(attempts-1));
        healthySince={};
    }
    void completed(Clock::time_point now){
        if(healthySince==Clock::time_point{})healthySince=now;
        if(now-healthySince>=std::chrono::seconds(30))attempts=0;
    }
    void reset(){attempts=0;retryAt={};healthySince={};}
};
}
