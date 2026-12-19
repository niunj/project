#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace vsgraysim::render::detail {

inline constexpr int cloudBinSide=12;
inline constexpr int cloudObjectsLimit=cloudBinSide*cloudBinSide;
inline constexpr float cloudObjectHalfSpan=40000.f;
inline constexpr float cloudBinWidth=2.f*cloudObjectHalfSpan/cloudBinSide;

struct CloudObject {
    std::array<float,4> centerAndDensity{};
    std::array<float,4> radiiAndReach{};
    std::array<float,4> shape{};
    float ageSeconds=0;
    float stratiform=0;
};

struct CloudObjectInput {
    double seconds=0;
    float cover=0,base=500,top=1600;
    std::array<float,2> wind{}; // east and north in the weather chart
    uint32_t seed=1;
    float overcastAmount=-1;
    bool overcast=false;
    // Native visual profile. The equipment weather field omits this and
    // continues to use its existing condensate geometry.
    float stratiform=0, rain=0, snow=0;
    std::array<double,2> windTravel{};
};

struct CloudObjects {
    std::array<CloudObject,cloudObjectsLimit> objects{};
    uint32_t count=0;
};

inline float cloudObjectRandom(uint32_t seed) {
    seed=(seed^(seed>>16))*0x7feb352du;
    seed=(seed^(seed>>15))*0x846ca68bu;
    return float((seed^(seed>>16))>>8)/16777216.f;
}

// Cloud identity is stable for a fixed weather chart. Both windowing paths
// consume these object records and own their respective device resources.
inline CloudObjects makeCloudObjects(const CloudObjectInput& input) {
    CloudObjects output;
    if(input.cover<=0.f||input.top<=input.base)return output;
    const bool authored=input.overcastAmount>=0.f;
    const bool layer=input.overcast&&!authored;
    const float grey=authored?std::clamp(input.overcastAmount,0.f,1.f):0.f;
    const float depth=input.top-input.base;
    const float windLength=std::hypot(input.wind[0],input.wind[1]);
    constexpr double pi=3.14159265358979323846;
    const auto smooth=[](float x) {x=std::clamp(x,0.f,1.f);return x*x*(3.f-2.f*x);};
    for(int z=0;z<cloudBinSide;++z)for(int x=0;x<cloudBinSide;++x) {
        if(layer&&(x%2||z%2))continue;
        const uint32_t id=input.seed+uint32_t(x+z*cloudBinSide)*7919u;
        const auto random=[id](uint32_t stream){return cloudObjectRandom(id+stream*0x9e3779b9u);};
        if(!layer&&random(1)>.10f+.89f*input.cover)continue;
        const float membership=authored?smooth((.10f+.89f*input.cover-random(1))/.10f):1.f;
        const float life=80.f+150.f*random(2);
        const double cycles=input.seconds/life+random(3);
        const float age=float(cycles-std::floor(cycles));
        const float oscillation=layer?std::sin(float(std::remainder(cycles,1.)*2.*pi)):0.f;
        const float envelope=membership*(layer ? .78f+.22f*oscillation : smooth(age/.19f)*smooth((1.f-age)/.30f));
        const float growth=layer ? .93f+.07f*oscillation : .59f+.41f*smooth(age/.48f);
        const float size=(layer ? 11100.f+1900.f*random(4) : 1460.f+2250.f*random(4))*growth*(1.f+.3f*grey);
        const float drift=.60f+.54f*random(5);
        const auto horizontal=[&](int cell,float jitter,float speed) {
            const double base=(cell+(layer ? 1.f : .5f)+.67f*(jitter-.5f))*cloudBinWidth-cloudObjectHalfSpan;
            return float(layer ? std::remainder(base+speed*input.seconds,2.*cloudObjectHalfSpan) : base+speed*life*age);
        };
        const float rise=layer ? .5f+.5f*oscillation : age;
        auto centreY=input.base+depth*(layer ? .44f+.12f*random(7) : .22f+.32f*random(7))+
            (110.f+130.f*random(8))*rise;
        const float development=random(10);
        float halfHeight=std::min(depth*(layer ? .29f+.11f*development : .11f+.31f*development*development)*growth,
            std::max(1.f,(std::min(centreY-input.base,input.top-centreY))/1.95f));
        if(!layer) {
            const float base=input.base+std::min(140.f,.04f*depth)*random(7)+(45.f+55.f*random(8))*rise;
            halfHeight=std::min({depth*(.115f+.29f*development)*growth,
                size*(.22f+.66f*development*development),std::max(1.f,(input.top-base)/2.80f)});
            centreY=base+.82f*halfHeight;
        }
        const float length=size*(.69f+.57f*random(11));
        const float yaw=windLength>.01f ? std::atan2(input.wind[1],input.wind[0])+1.4f*(random(12)-.5f) :
            2.f*float(pi)*random(12);
        auto& object=output.objects[output.count++];
        object.centerAndDensity={horizontal(x,random(6),input.wind[0]*drift),centreY,
            horizontal(z,random(9),input.wind[1]*drift),
            envelope*(layer ? .20f+.11f*random(13) : .036f+.094f*random(13))*(1.f+.8f*grey)};
        object.radiiAndReach={size,halfHeight,length,std::max(size,length)*2.40f};
        object.shape={std::cos(yaw),std::sin(yaw),random(14),random(15)};
        object.ageSeconds=life*age;
        if(input.stratiform>0.f) {
            // Neighbouring cells mature at different times. Every object
            // morphs continuously, but only the current cohort needs both
            // density profiles. Resolve the timing from the stable cell ID.
            constexpr float morphWidth=.34f;
            const float onset=(1.f-morphWidth)*random(16);
            const float deck=smooth((input.stratiform-onset)/morphWidth);
            if(deck<=0.f)continue;
            object.stratiform=deck;
            const float width=cloudBinWidth*(1.02f+.23f*random(4)+.15f*input.rain);
            const float length=cloudBinWidth*(.98f+.21f*random(11)+.16f*input.snow);
            const float sheetBase=input.base+depth*(.035f+.052f*random(7));
            const float sheetHeight=depth*(.15f+.075f*development+.21f*input.rain-.035f*input.snow);
            const auto advect=[&](int cell,float jitter,double travelled) {
                const double centre=(cell+.5+.38*(jitter-.5))*cloudBinWidth-cloudObjectHalfSpan;
                return float(std::remainder(centre+travelled*drift,2.*cloudObjectHalfSpan));
            };
            // Keep the same seeded objects. The weather transition widens
            // their overlap and changes the base/optical depth continuously.
            const std::array sheetCentre{
                advect(x,random(6),input.windTravel[0]),sheetBase+.76f*sheetHeight,
                advect(z,random(9),input.windTravel[1]),
                membership*(.112f+.038f*random(13)+.085f*input.rain-.020f*input.snow)};
            const std::array sheetRadii{width,sheetHeight,length,1.48f*std::max(width,length)};
            for(size_t axis=0;axis<4;++axis) {
                object.centerAndDensity[axis]=std::lerp(object.centerAndDensity[axis],sheetCentre[axis],deck);
                object.radiiAndReach[axis]=std::lerp(object.radiiAndReach[axis],sheetRadii[axis],deck);
            }
            if(deck<1.f)object.radiiAndReach[3]=2.4f*std::max(object.radiiAndReach[0],object.radiiAndReach[2]);
            // A persistent layer should not repeatedly evaporate and reappear.
            // The periodic age in this branch only provides a history key.
            const float sheetAge=float(input.seconds-4096.*std::floor(input.seconds/4096.));
            object.ageSeconds=std::lerp(object.ageSeconds,sheetAge,deck);
        }
    }
    return output;
}

}
