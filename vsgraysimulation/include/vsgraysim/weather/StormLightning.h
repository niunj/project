#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>

namespace vsgraysim::weather {

struct StormLightning {
    double seconds; // Emission time on the authoritative scene timeline.
    float eastM,northM,baseM; // East/north from the regional anchor, base altitude above sea level.
    float strength;
    uint32_t seed;
};

inline constexpr double stormSlotSeconds=12.;

inline int64_t stormFlashSlot(double seconds) {
    if(!std::isfinite(seconds))return -1;
    return int64_t(std::floor(std::clamp(seconds,-1.e12,1.e12)/stormSlotSeconds));
}

inline uint32_t stormHash(uint32_t value) {
    value=(value^(value>>16u))*0x7feb352du;
    value=(value^(value>>15u))*0x846ca68bu;
    return value^(value>>16u);
}

inline float stormRandom(uint32_t seed) {
    return float(stormHash(seed)>>8u)*0x1p-24f;
}

inline uint32_t stormRegionSeed(double latitude,double longitude) {
    const auto coordinate=[](double value) {
        return std::isfinite(value)?uint32_t(int32_t(std::llround(std::clamp(value,-360.,360.)*4096.))):0u;
    };
    return stormHash(coordinate(latitude)^stormHash(coordinate(longitude)));
}

inline std::array<float,2> stormCoreEastNorth(double latitude,double longitude) {
    const auto region=stormRegionSeed(latitude,longitude);
    return {1900.f*(stormRandom(region+1u)-.5f),4500.f+1200.f*stormRandom(region+2u)};
}

// The candidate time is independent of the current weather. Readers may
// sample the weather timeline at emission time, including delayed sound.
inline StormLightning stormLightningCandidate(int64_t slot,double latitude,double longitude,double cloudBaseM) {
    const auto region=stormRegionSeed(latitude,longitude);
    const uint64_t slotBits=uint64_t(slot);
    const auto seed=stormHash(uint32_t(slotBits)^stormHash(uint32_t(slotBits>>32u))^region);
    const auto core=stormCoreEastNorth(latitude,longitude);
    return {double(slot)*stormSlotSeconds+1.1+9.3*stormRandom(seed),
        core[0]+760.f*(stormRandom(seed+1u)-.5f),core[1]+760.f*(stormRandom(seed+2u)-.5f),
        float(cloudBaseM),.52f+.48f*stormRandom(seed+3u),seed};
}

inline std::optional<StormLightning> stormLightning(int64_t slot,double latitude,double longitude,
    double activity,double cloudBaseM) {
    if(slot<0||!(activity>0.)||!std::isfinite(activity)||!std::isfinite(cloudBaseM)||cloudBaseM<=0.)return std::nullopt;
    auto event=stormLightningCandidate(slot,latitude,longitude,cloudBaseM);
    if(stormRandom(event.seed+4u)>=std::min(1.,activity))return std::nullopt;
    event.strength*=float(std::min(1.,activity));
    return event;
}

inline float stormFlashRadiance(const StormLightning& event,double seconds) {
    const auto age=seconds-event.seconds;
    if(!(age>=0.&&age<.36))return 0.f;
    const auto pulse=[age](double start,double decay) {
        const auto t=age-start;
        return t>=0.?std::min(1.,t/.008)*std::exp(-std::max(0.,t-.008)/decay):0.;
    };
    const double fade=std::clamp((.36-age)/.075,0.,1.);
    return event.strength*float(fade*(pulse(0.,.040)+.46*pulse(.081,.031)+.28*pulse(.174,.041)));
}

}
