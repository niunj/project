#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>

namespace vsgraysim::earth::detail {

// Certify short display-plane continuations along shared edges of matte,
// upward-facing source cells. Each edge carries eight independently tested
// segments. Bits are ordered -X, +X, -Z, +Z. A missing bit preserves the exact
// footprint of thin geometry at silhouettes, openings and material changes.
inline void publishSolidContinuity(std::vector<std::shared_ptr<render::NativeSolidPage>>& pages,
    const std::array<uint32_t,3>& dimensions,double cellSize) {
    using namespace render;
    constexpr uint32_t side=NativeSolidPage::edge;
    constexpr uint32_t baseFlags=NativeSolidCell::Occupied|NativeSolidCell::Contour|NativeSolidCell::Thin;
    const std::array bricks{(dimensions[0]+side-1)/side,(dimensions[1]+side-1)/side,(dimensions[2]+side-1)/side};
    struct Cell {
        NativeSolidPage* page=nullptr;
        uint32_t index=0;
        std::array<double,3> normal{};
        double plane=0.0;
    };
    const auto patchAt=[](const Cell& cell) {
        return cell.page->displayCells.empty()?NativeSolidDisplayPatch{}:
            std::bit_cast<NativeSolidDisplayPatch>(cell.page->displayCells[cell.index]);
    };
    const auto sample=[&](std::array<uint32_t,3> at) {
        const auto page=pages[(size_t(at[2]/side)*bricks[1]+at[1]/side)*bricks[0]+at[0]/side].get();
        if(!page)return Cell{};
        const uint32_t index=((at[2]%side)*side+at[1]%side)*side+at[0]%side;
        const auto& cell=page->cells[index];
        const auto flags=cell.surface>>24u;
        if((flags&(baseFlags|NativeSolidCell::Glass))!=baseFlags||
           (cell.rgba>>24u)<250u||(cell.surface&255u)<166u||
           ((cell.surface>>8u)&255u)!=0u||(cell.shadingNormal>>24u)!=255u)return Cell{};
        std::array<double,3> normal;
        for(uint32_t axis=0;axis<3;++axis) {
            const auto byte=int((cell.normal>>(8u*axis))&255u);
            normal[axis]=double(byte<128?byte:byte-256);
        }
        const auto length=std::hypot(normal[0],normal[1],normal[2]);
        if(normal[1]<=.94*length)return Cell{};
        for(auto& component:normal)component/=length;
        return Cell{page,index,normal,cell.plane/cellSize};
    };
    const auto covered=[](const NativeSolidDisplayPatch& patch,uint32_t face,uint32_t segment) {
        if((patch.mask[0]|patch.mask[1])==0u)return true;
        if(patch.projectionAxis()!=1u)return false;
        const auto along=face<2u?1u:0u;
        const auto across=1u-along;
        const auto edge=(face&1u)?7u:0u;
        const auto edgeBound=(patch.bounds>>(8u*(across+2u*(face&1u))))&255u;
        if((face&1u)?edgeBound<249u:edgeBound>6u)return false;
        const auto bit=face<2u?segment*8u+edge:edge*8u+segment;
        return (patch.mask[bit>>5u]&(1u<<(bit&31u)))!=0u;
    };
    const auto setSegments=[&](const Cell& cell,uint32_t edge,uint32_t segments) {
        auto& data=cell.page->displayCells;
        if(data.empty())data.resize(NativeSolidPage::cellCount);
        auto patch=patchAt(cell);
        // Empty coverage still means a full analytical footprint.
        if((patch.mask[0]|patch.mask[1])==0u)patch.projectionAndCount=(patch.projectionAndCount&~3u)|1u;
        patch.continuation|=segments<<(8u*edge);
        data[cell.index]=std::bit_cast<NativeSolidCell>(patch);
    };
    for(size_t index=0;index<pages.size();++index) {
        if(!pages[index])continue;
        const std::array first{uint32_t(index%bricks[0])*side,uint32_t(index/bricks[0]%bricks[1])*side,
            uint32_t(index/bricks[0]/bricks[1])*side};
        for(uint32_t z=first[2];z<std::min(first[2]+side,dimensions[2]);++z)
            for(uint32_t y=first[1];y<std::min(first[1]+side,dimensions[1]);++y)
                for(uint32_t x=first[0];x<std::min(first[0]+side,dimensions[0]);++x) {
                    const std::array at{x,y,z};
                    const auto current=sample(at);
                    if(!current.page)continue;
                    const auto currentPatch=patchAt(current);
                    for(uint32_t axis:{0u,2u}) {
                        auto adjacent=at;
                        if(++adjacent[axis]>=dimensions[axis])continue;
                        const auto along=2u-axis;
                        for(uint32_t nextY=(y>0u?y-1u:0u);nextY<std::min(y+2u,dimensions[1]);++nextY) {
                            adjacent[1]=nextY;
                            const auto next=sample(adjacent);
                            if(!next.page)continue;
                            const double similarity=current.normal[0]*next.normal[0]+current.normal[1]*next.normal[1]+
                                current.normal[2]*next.normal[2];
                            if(similarity<.978)continue;
                            const auto nextPatch=patchAt(next);
                            uint32_t segments=0u;
                            for(uint32_t bin=0u;bin<8u;++bin) {
                                if(!covered(currentPatch,axis+1u,bin)||!covered(nextPatch,axis,bin))continue;
                                const auto parameter=(bin+.5)/8.-.5;
                                const auto height=[&](const Cell& cell,uint32_t owner,double acrossEdge) {
                                    return owner+.5+(cell.plane-cell.normal[axis]*acrossEdge-
                                        cell.normal[along]*parameter)/cell.normal[1];
                                };
                                if(std::abs(height(current,y,.5)-height(next,nextY,-.5))<=.06)
                                    segments|=1u<<bin;
                            }
                            if(!segments)continue;
                            setSegments(current,axis+1u,segments);
                            setSegments(next,axis,segments);
                        }
                    }
                }
    }
}
}
