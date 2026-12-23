#include "ScientificAtmosphere.h"
#include <vsgraysim/engine/Science.h>
#include <vsgraysim/earth/SceneWeather.h>
#include <vsgraysim/engine/Resources.h>
#include <algorithm>
#include <cstring>
#include <cmath>

namespace vsgraysim::earth {
namespace {
constexpr double heights[]={0,500,1500,3000,8000,15000};
constexpr double firstRangeM=15.625; // x4, 1 km is knot 3
struct Entry {
    std::array<double,12> key{};
    InfraredColumn column{};
};
}

InfraredColumn infraredColumn(const SceneWeatherState& w,double turbidity,double datum,double lo,double hi,bool persistent) {
    // No invalidation by camera pose or tick. The scientific release is immutable
    // in this process. Keep a bounded worker-local copy per active passband.
    static thread_local std::array<Entry,4> cache;
    static thread_local unsigned next=0;
    const std::array<double,12> key={w.temperature,w.humidity,w.visibility,w.windSpeed,w.rain,w.snow,
                                     w.cloudBase,w.cloudTop,w.fogHeight,turbidity,lo,hi};
    for(auto& entry:cache)if(entry.column[0]&&entry.key==key) {
        auto copy=entry.column;
        copy[1]=float(datum);
        return copy;
    }
    InfraredColumn result{1,0,float(w.temperature),0};
    const sdk::AirState air{w.temperature,w.humidity,w.visibility,w.windSpeed,w.rain,w.snow,
                            w.cloudBase,w.cloudTop,w.fogHeight,turbidity};
    const auto& science=sdk::Science::shared();
    auto compute=[&]{
        for(int h=0;h<6;++h){
            double distance=firstRangeM;
            for(int i=0;i<8;++i,distance*=4){
                const auto q=science.transport(air,{lo,hi,distance,heights[h],heights[h],"camera"},
                                              sdk::ScienceMode::Engineering);
                const double bb=q.observerBlackbody*(1-q.transmittance);
                const int idx=4+h*16+i*2;
                result[idx]=float(-std::log(std::max(1.e-30,q.transmittance)));
                result[idx+1]=bb>0?float(q.pathRadiance/bb):0;
            }
        }
    };
    // Keep continuous transitions out of the persistent store. A stable
    // profile is shared between the viewport and simulation processes.
    if(persistent) {
        sdk::Computation task{"science.atmosphere","camera-column-hydrometeor-v2-6x8",
            science.release()+"/"+nlohmann::json(key).dump(),1,{},sizeof(result)};
        auto bytes=sdk::Resources::shared().reuse(task,[&]{
            compute();
            sdk::Resources::Bytes data(sizeof(result));
            std::memcpy(data.data(),result.data(),sizeof(result));
            return data;
        });
        std::memcpy(result.data(),bytes.data(),sizeof(result));
    }else compute();
    result[1]=float(datum);
    cache[next++%cache.size()]={key,result};
    return result;
}

std::pair<double,double> sampleColumn(const InfraredColumn& table,double height,double distance) {
    double z=std::clamp(height+table[1],0.,15000.);
    int h=0;
    while(h<4&&z>heights[h+1])++h;
    const double f=(z-heights[h])/(heights[h+1]-heights[h]);
    const double r=std::clamp(std::log2(std::max(firstRangeM,distance)/firstRangeM)*.5,0.,7.);
    const int i=std::min(6,int(r));
    const int at=4+h*16+i*2;
    auto eval=[&](int offset) {
        auto value=[&](int k){return std::lerp(double(table[k]),double(table[k+16]),f);};
        double a=value(at+offset),b=value(at+offset+2);
        // Log depth vs log distance exactly recovers grey Beer extinction.
        if(!offset&&a>0&&b>0)return a*std::pow(b/a,r-i);
        return std::lerp(a,b,r-i);
    };
    return {eval(0)*std::clamp(distance/firstRangeM,0.,1.),eval(1)};
}
}
