#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>
#include <bit>
#include <span>

namespace vsgraysim::render::detail {

// Wire format for a regular height brick. Retain h00 as IEEE bits to avoid
// changing grazing hits by one ULP when the device divides by 65535.
struct alignas(16) TerrainBuildJob {
    std::array<uint32_t,4> header; // slot, width, depth, first colour chart
    std::array<std::array<uint32_t,4>,64> columns; // h00, h10|h01, h11, sRGB
};
static_assert(sizeof(TerrainBuildJob)==1040 && sizeof(NativeSolidCell)==24);

// Only the canonical rectangular raster format is eligible. Callers first
// certify a single height layer via brickBoundsWord. Edited, sparse and
// nonstandard pages use the lossless general upload path.
inline bool encodeTerrainBrick(std::span<const NativeSolidCell> page,uint32_t slot,TerrainBuildJob& out) {
    using Cell=NativeSolidCell;
    if(page.size()!=NativeSolidPage::cellCount)return false;
    const auto first=page.front().emission;
    const auto chart=first?Cell::ColorPatch:0u;
    const auto surface=0x00ff00dbu|((Cell::Occupied|Cell::Contour|Cell::HeightPatch|chart)<<24);
    const auto axis=first?(1u|Cell::colorPatchFine):0u;
    uint32_t width=0,depth=0;
    while(width<8&&page[width].surface)++width;
    while(depth<8&&page[64*depth].surface)++depth;
    if(!width||!depth)return false;
    out.header={slot,width,depth,first};
    for(uint32_t z=0;z<8;++z)for(uint32_t x=0;x<8;++x) {
        const auto& c=page[64*z+x];
        if(x>=width||z>=depth) {
            if(c!=Cell{})return false;
            continue;
        }
        if(c.surface!=surface||(c.normal>>24)!=axis||(c.shadingNormal>>24)||
           c.emission!=(first?first+4*(z*width+x):0))return false;
        out.columns[8*z+x]={std::bit_cast<uint32_t>(c.plane),
            (c.normal&65535u)|(c.shadingNormal<<16),
            ((c.normal>>16)&255u)|((c.shadingNormal>>8)&65280u),c.rgba};
    }
    return true;
}
}
