#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace vsgraysim::render {
// A busy geometry pass must not prevent cheap skies or reflections from
// using spare time. All samples are completed GPU intervals, never CPU waits.
class GpuPassQuality {
public:
    enum Pass : unsigned { Ground, Solid, Lighting, Clouds, Ocean, Count };
    using Values=std::array<float,Count>;
    struct Plan {
        uint64_t epoch=0;
        std::array<uint8_t,Count> tier{};
        Values allowance{};
        bool active=false;
    };
    void reset(){
        const auto epoch=plan.epoch+1;
        *this={};
        plan.epoch=epoch;
    }
    Plan select(float target,uint8_t priority,bool pressure){
        if(!priority||pressure||!(target>0)||!std::isfinite(target))target=0;
        if(target!=budget||priority!=importance){
            reset();
            budget=target;
            importance=priority;
            plan.active=target>0;
        }
        return plan;
    }
    void retire(const Plan& ticket,float frameMs,const Values& cost,const Values& fraction){
        if(!plan.active||ticket.epoch!=plan.epoch||!std::isfinite(frameMs)||frameMs<=0)return;
        for(unsigned i=0;i<Count;++i)
            if(!std::isfinite(cost[i])||cost[i]<0||!std::isfinite(fraction[i]))return;
        // Leave time for transfers, primary visibility, compositing and
        // presentation. Only charge each timestamp interval once.
        constexpr Values weight{.39f,.25f,.15f,.11f,.10f};
        constexpr Values marginal{.18f,.095f,.45f,.65f,.23f};
        float measured=0,normalization=0;
        Values shares{};
        for(unsigned i=0;i<Count;++i){
            measured+=cost[i];
            if(fraction[i]>0){
                shares[i]=weight[i]*(.35f+.65f*std::sqrt(std::min(fraction[i],1.f)));
                normalization+=shares[i];
            }
        }
        const float pool=std::max(0.f,budget*.96f-std::max(0.f,frameMs-measured));
        float spare=std::max(0.f,pool-measured);
        // Charge expensive upgrades last. Per-pass cooldown also prevents
        // two transiently overloaded views from repeatedly promoting together.
        for(Pass p:{Clouds,Ocean,Ground,Solid,Lighting}){
            auto& state=states[p];
            auto& tier=plan.tier[p];
            if(!shares[p]){tier=0;state={};plan.allowance[p]=0;continue;}
            const float allowance=pool*shares[p]/normalization;
            plan.allowance[p]=allowance;
            if(ticket.tier[p]!=tier)continue;
            state.mean=state.mean?std::lerp(state.mean,cost[p],.25f):cost[p];
            if(state.cooldown)--state.cooldown;
            const bool expensive=state.mean>allowance*1.12f;
            const bool over=frameMs>budget*1.06f;
            // Changing the solar disk range invalidates its visibility
            // suffix. Never price a cold launch as a cache hit. The guard
            // is capped for relaxed capture deadlines.
            const float reserve=p==Lighting?std::min(5.f,.14f*budget):.025f;
            const float extra=std::max(reserve,state.mean*marginal[p]);
            if(tier&&(frameMs>budget*1.45f||(over&&(expensive||state.mean>budget*.09f)))) {
                state.fast=0;
                if(++state.slow>=2||frameMs>budget*1.45f){
                    tier=frameMs>budget*1.45f?0:tier-1;
                    state={};state.cooldown=16;
                }
                continue;
            }
            state.slow=0;
            if(state.cooldown||tier>=(importance>=2?2:1)||extra>spare||
               state.mean+extra>allowance+spare*.6f||cost[p]>allowance*1.1f+spare*.5f) {
                state.fast=0;
                continue;
            }
            if(++state.fast>=6){
                ++tier;state.fast=0;
                spare-=extra;
            }
        }
    }
private:
    struct State {float mean=0;unsigned fast=0,slow=0,cooldown=0;};
    std::array<State,Count> states{};
    float budget=0;
    uint8_t importance=0;
    Plan plan;
};
}
