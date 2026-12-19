#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace vsgraysim::earth {
struct EmissionRgb {float r,g,b;};
// E5B9G9R9 shared-exponent radiance. The archive always stores low byte first.
// Exponent zero represents components in units of 2^-24.
inline uint32_t packEmissionRgb(const EmissionRgb& radiance) {
    const auto finite=[](float value){return std::isfinite(value)?std::clamp(value,0.f,65408.f):0.f;};
    const EmissionRgb c{finite(radiance.r),finite(radiance.g),finite(radiance.b)};
    const float peak=std::max({c.r,c.g,c.b});
    if(peak<0x1p-25f)return 0;
    int exponent=std::clamp(std::ilogb(peak)+16,0,31);
    float scale=std::ldexp(1.f,24-exponent);
    if(std::lround(peak*scale)==512&&exponent<31){++exponent;scale*=.5f;}
    const auto q=[&](float value){return uint32_t(std::min(511L,std::lround(value*scale)));};
    return q(c.r)|(q(c.g)<<9)|(q(c.b)<<18)|(uint32_t(exponent)<<27);
}

inline void writeEmissionRgb(uint8_t* pixel,const EmissionRgb& radiance) {
    const auto packed=packEmissionRgb(radiance);
    for(unsigned i=0;i<4;++i)pixel[i]=uint8_t(packed>>(8*i));
}

inline uint32_t emissionWord(const uint8_t* pixel) {
    return uint32_t(pixel[0])|(uint32_t(pixel[1])<<8)|(uint32_t(pixel[2])<<16)|(uint32_t(pixel[3])<<24);
}


inline EmissionRgb readEmissionRgb(const uint8_t* pixel,bool hdr) {
    if(!hdr)return {pixel[0]/255.f,pixel[1]/255.f,pixel[2]/255.f};
    const auto packed=emissionWord(pixel);
    const float scale=std::ldexp(1.f,int(packed>>27)-24);
    return {float(packed&511)*scale,float((packed>>9)&511)*scale,float((packed>>18)&511)*scale};
}
}
