#pragma once
#include <algorithm>
#include <cstdint>
#include <cstddef>
#include <cmath>

namespace vsgraysim::render {

// The device-wide limit never depends on which viewport recorded last.
// A viewport changes its own reuse horizon and optional read replicas only.
struct GpuQualityPlan {
    enum class Layer : uint8_t { Transient, Lighting, Weather, Atmosphere };
    uint64_t deviceBytes=0, replicaBytes=0;
    uint32_t weatherVersions=3, probeVersions=96, overlaySlots=1024;
    uint8_t priority=1;
    static GpuQualityPlan select(uint64_t working,uint64_t retention,uint64_t cap,
                                 unsigned clients,bool pressure,uint8_t priority,
                                 uint64_t pixels,uint64_t bricks,uint64_t brickBytes=12288) {
        constexpr uint64_t MiB=1u<<20;
        GpuQualityPlan q;
        q.priority=std::min<uint8_t>(priority,3);
        q.deviceBytes=std::min<uint64_t>(cap/std::max(clients,1u),
            pressure?4*MiB:std::clamp<uint64_t>(working/64,8*MiB,32*MiB));
        const bool heavy=pixels>=3840ull*2160||bricks>=8192;
        if(pressure||!q.priority){
            q.weatherVersions=1;q.probeVersions=24;q.overlaySlots=pressure?0:256;
        }else if(q.priority>=2&&q.deviceBytes>=16*MiB){
            q.weatherVersions=heavy?3:5;
            q.probeVersions=heavy?192:128;
        }
        if(!pressure&&q.priority) {
            // Limit the optional private bank to a fraction of this
            // viewport's working set. Never reserve this capacity up front.
            q.overlaySlots=uint32_t(std::min<uint64_t>(16384,working/(q.priority>=2?4:8)/std::max<uint64_t>(1,brickBytes)));
        }
        // A second physical copy is justified only for hot readers with
        // headroom. Never force the base brick bank out for replicas.
        if(!pressure&&clients>1&&q.priority==3){
            q.replicaBytes=std::min({retention,working/2,256*MiB});
        }else if(!pressure&&q.priority&&clients>1&&(clients>=3||q.priority==2)){
            q.replicaBytes=std::min({retention/2,working/(heavy?8:4),uint64_t(q.priority==2?128:32)*MiB});
        }
        return q;
    }
};

// One controller per view, fed only at fence retirement. Promotions require
// sustained headroom; a slow promotion gets a longer retry interval. Never
// trade the baseline image, simulation precision or render extent for time.
class GpuAdaptiveQuality {
public:
    struct Decision {
        uint64_t epoch=0;
        uint8_t tier=0;
        float budgetMs=0;
    };
    void reset() {
        ++current.epoch;
        current.tier=0;
        current.budgetMs=0;
        average=0;
        fast=slow=cooldown=0;
    }
    Decision select(float budgetMs,uint8_t priority,bool pressure) {
        if(priority==0||pressure||!std::isfinite(budgetMs)||budgetMs<=0)budgetMs=0;
        if(current.budgetMs!=budgetMs||priority!=importance){
            reset();
            current.budgetMs=budgetMs;
            importance=priority;
        }
        return current;
    }
    void complete(Decision ticket,double ms) {
        if(!current.budgetMs||ticket.epoch!=current.epoch||!std::isfinite(ms)||ms<=0)return;
        const auto ratio=ms/current.budgetMs;
        average=average==0?ratio:std::lerp(average,ratio,.25);
        if(cooldown)--cooldown;
        if(current.tier&&ratio>1.05){
            fast=0;
            if(++slow>=2||ratio>1.5) {
                current.tier=ratio>1.5?0:current.tier-1;
                ++current.epoch;
                fast=slow=0;
                cooldown=24;
                average=0;
            }
            return;
        }
        slow=0;
        const auto ceiling=importance>=2?2:1;
        if(current.tier>=ceiling||cooldown||ratio>.80||average>.70){fast=0;return;}
        if(++fast>=6) {
            ++current.tier;
            ++current.epoch;
            fast=0;
            average=0;
        }
    }
private:
    Decision current;
    double average=0;
    unsigned fast=0,slow=0,cooldown=0;
    uint8_t importance=0;
};
}
