#pragma once
#include <vsgraysim/process/Process.h>
#include <memory>
#include <stdexcept>

namespace vsgraysim::process {
// Affinity keys are private to the host. Reuse never crosses a session.
// The pool may supervise replayable workers only. World recovery needs an
// explicit checkpoint and remains a host decision.
class ProcessPool {
public:
    struct Worker {
        enum class State {Idle,Running,Draining,Backoff,Failed};
        Launch spec;
        Child child;
        RestartPolicy recovery;
        State state=State::Idle;
        Clock::time_point deadline{},healthySince{};
        std::string error;
        bool active(){return state==State::Running&&child.running();}
        bool recovering() const{return state==State::Backoff||state==State::Draining;}
        void start(Clock::time_point now){
            recovery.cancel();
            try {
                child.start(spec);
                state=State::Running;error.clear();
                deadline=now+std::chrono::minutes(3);
                healthySince=now;
            } catch(const std::exception& e){failed(now,e.what());}
        }
        void replace(Clock::time_point now){
            recovery.reset();
            if(!child.running()){start(now);return;}
            state=State::Draining;
            child.closeInput();
            deadline=now+std::chrono::seconds(4);
        }
        void close(){
            recovery.cancel();state=State::Idle;child.closeInput();
        }
        void pulse(Clock::time_point now){
            if(state!=State::Running)return;
            deadline=now+std::chrono::minutes(3);
            if(now-healthySince>std::chrono::seconds(60))recovery.reset();
        }
        void failed(Clock::time_point now,std::string reason){
            error=std::move(reason);
            state=recovery.fail(now,true)?State::Backoff:State::Failed;
        }
        // Before retrying the host must invalidate old publications.
        template<class Reset> void poll(Clock::time_point now,Reset reset){
            if(state==State::Idle||state==State::Failed)return;
            if(child.running()){
                if(now>=deadline)child.kill();
                return;
            }
            if(state==State::Running)failed(now,"worker exit "+std::to_string(child.exitCode()));
            if(state==State::Draining)start(now);
            else if(state==State::Backoff&&recovery.due(now)){
                try {reset();start(now);}catch(const std::exception& e){failed(now,e.what());}
            }
        }
    };
    using Handle=std::shared_ptr<Worker>;
    Handle acquire(const std::string& affinity){
        for(auto it=workers_.begin();it!=workers_.end();)
            if(it->second.expired())it=workers_.erase(it);else ++it;
        auto& slot=workers_[affinity];
        if(auto worker=slot.lock())return worker;
        auto worker=std::make_shared<Worker>();
        slot=worker;return worker;
    }
private:
    std::map<std::string,std::weak_ptr<Worker>> workers_;
};
}
