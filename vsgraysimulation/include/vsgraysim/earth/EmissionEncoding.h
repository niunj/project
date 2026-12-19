#pragma once

#include <vsg/maths/vec3.h>
#include "EmissionPack.h"
#include <cmath>
#include <cstdint>

namespace vsgraysim::earth {

inline uint32_t encodeEmission(const vsg::vec3& c) {
    return packEmissionRgb({c.r,c.g,c.b});
}
inline void writeEmission(uint8_t* pixel,const vsg::vec3& c) {
    writeEmissionRgb(pixel,{c.r,c.g,c.b});
}

inline vsg::vec3 readEmission(const uint8_t* pixel,bool hdr) {
    const auto rgb=readEmissionRgb(pixel,hdr);
    return {rgb.r,rgb.g,rgb.b};
}
}
