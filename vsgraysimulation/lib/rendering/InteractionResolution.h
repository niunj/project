#pragma once
#include <algorithm>
#include <cstdint>

namespace vsgraysim::render::detail {
// A single scale for the shared attachment set. Sample only completed frames.
// Never chase isolated timing spikes or promote mid-drag after a single fast frame.
struct InteractionResolution {
    unsigned percent=100,slow=0,fast=0;
    double nativeMs=0;
    static constexpr double budget=1000./30.;
    void completed(double ms,bool reduced) {
        if(!(ms>0))return;
        if(!reduced){
            nativeMs=nativeMs>0?nativeMs*.75+ms*.25:ms;
            return;
        }
        slow=ms>budget*.94?slow+1:0;
        fast=ms<budget*.50?fast+1:0;
    }
    unsigned choose(bool motion) const {
        if(!motion)return 100;
        if(percent==100) {
            if(nativeMs>0&&nativeMs<budget*.65)return 100;
            if(nativeMs<=0||nativeMs>45)return 50;
            return nativeMs>27?67:80;
        }
        if(slow>=2)return percent>67?67:50;
        if(fast>=24)return percent<67?67:80;
        return percent;
    }
    void applied(unsigned value){percent=value;slow=fast=0;}
    static uint32_t scaled(uint32_t size,unsigned scale){
        return uint32_t((uint64_t(size)*scale+99)/100);
    }
};
}
