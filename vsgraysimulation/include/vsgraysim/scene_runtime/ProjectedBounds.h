#pragma once
#include <vsgraysim/render/NativeVoxelScene.h>
#include <algorithm>
#include <cmath>

namespace vsgraysim::render {
struct ProjectedCoverage {float pixels=0,priority=0;};

inline ProjectedCoverage projectedCoverage(const NativeVec3& lo,const NativeVec3& hi,float uvSpan,const NativeMatrix& clip,uint32_t width,uint32_t height) {
    std::array<float,2> low{1.f,1.f},high{-1.f,-1.f};
    uint32_t excluded=63;
    bool crossesEye=false;
    for(unsigned corner=0;corner<8;++corner) {
        const std::array point{(corner&1u)?hi[0]:lo[0],(corner&2u)?hi[1]:lo[1],
                               (corner&4u)?hi[2]:lo[2]};
        std::array<float,4> p;
        for(size_t i=0;i<4;++i)p[i]=clip[i]*point[0]+clip[4+i]*point[1]+clip[8+i]*point[2]+clip[12+i];
        const float guard=1.e-5f*std::max(1.f,std::abs(p[3]));
        uint32_t outside=uint32_t(p[0]+p[3]<-guard)|uint32_t(p[0]-p[3]>guard)<<1u|
            uint32_t(p[1]+p[3]<-guard)<<2u|uint32_t(p[1]-p[3]>guard)<<3u|
            uint32_t(p[2]<-guard)<<4u|uint32_t(p[2]-p[3]>guard)<<5u;
        excluded&=outside;
        if(p[3]<=guard) {crossesEye=true;continue;}
        for(size_t axis=0;axis<2;++axis) {
            const float screen=std::clamp(p[axis]/p[3],-1.f,1.f);
            low[axis]=std::min(low[axis],screen);
            high[axis]=std::max(high[axis],screen);
        }
    }
    if(excluded)return {};
    if(crossesEye)return {4096.f,float(width)*float(height)};
    const float dx=.5f*(high[0]-low[0])*width,dy=.5f*(high[1]-low[1])*height;
    return {std::max(dx,dy)/uvSpan,dx*dy};
}
}
