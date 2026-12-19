#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace vsgraysim::render::detail {

// One word per directory entry. Ordinary bricks retain their three slice
// masks. A one-layer height patch has a conservative roof for the entire
// brick (8 bits) and four 4x4 quadrants (6 bits each). A bilinear patch
// attains its maximum at a corner. Never certify thin or layered cells.
inline uint32_t brickBoundsWord(const NativeSolidPage& page) {
    uint32_t slices=0;
    bool heightOnly=page.displayCells.empty();
    std::array<uint32_t,4> roof{};
    for(uint32_t j=0;j<NativeSolidPage::cellCount;++j) {
        const auto& c=page.cells[j];
        const uint32_t flags=c.surface>>24;
        if(!(flags&(NativeSolidCell::Occupied|NativeSolidCell::Thin|NativeSolidCell::Contour)))continue;
        slices|=(1u<<(j&7u))|(256u<<((j>>3)&7u))|(65536u<<(j>>6));
        if(!(flags&NativeSolidCell::HeightPatch)||(j&56u))heightOnly=false;
        if(heightOnly) {
            const auto quadrant=((j>>2)&1u)|((j>>7)&2u);
            auto& h=roof[quadrant];
            h=std::max({h,uint32_t(std::ceil(std::clamp(c.plane,0.f,1.f)*65535.)),
                c.normal&65535u,c.shadingNormal&65535u,((c.normal>>16)&255u)|((c.shadingNormal>>8)&65280u)});
        }
        if(slices==0xffffffu)return slices;
    }
    if(!slices||!heightOnly)return slices;
    const auto maximum=*std::max_element(roof.begin(),roof.end());
    uint32_t result=std::max(1u,(maximum*255u+65534u)/65535u)<<24;
    for(uint32_t i=0;i<4;++i)result|=((roof[i]*63u+65534u)/65535u)<<(6*i);
    return result;
}

// Empty directory slots can instead hold six five-bit distances to the
// edge of a contiguous empty run. No run crosses an instance boundary.
inline void emptyBrickRuns(std::span<const uint32_t> directory,std::span<uint32_t> words,
                           std::array<uint32_t,3> dims) {
    if(std::find(directory.begin(),directory.end(),UINT32_MAX)==directory.end())return;
    const std::array<size_t,3> stride{1,dims[0],size_t(dims[0])*dims[1]};
    for(size_t i=0;i<words.size();++i)if(directory[i]==UINT32_MAX)words[i]=0;
    for(size_t axis=0;axis<3;++axis) {
        if(dims[axis]<2)continue;
        const auto step=stride[axis];
        for(uint32_t sign=0;sign<2;++sign) {
            const auto shift=10*axis+5*sign;
            for(size_t j=0;j<words.size();++j) {
                const auto i=sign?words.size()-1-j:j;
                if(directory[i]!=UINT32_MAX)continue;
                const auto coordinate=i/step%dims[axis];
                if(sign?coordinate+1==dims[axis]:coordinate==0)continue;
                const auto adjacent=sign?i+step:i-step;
                if(directory[adjacent]==UINT32_MAX)
                    words[i]|=std::min(31u,1u+((words[adjacent]>>shift)&31u))<<shift;
            }
        }
    }
}
}
