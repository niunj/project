#pragma once
#include <vsgraysim/render/NativeEarth.h>

namespace vsgraysim::render {
struct NativeEarthCharts {
    std::weak_ptr<const NativeEarthTile> owner;
    uint64_t revision=0;
    std::shared_ptr<const std::vector<uint32_t>> texels;
    std::vector<uint32_t> average;
};

namespace detail {
inline void earthChartColor(NativeSolidCell& c,std::vector<uint32_t>& texels,const NativeTexturePage& image,
                            uint32_t x,uint32_t z,uint32_t nx,uint32_t nz,
                            const uint32_t* columns=nullptr,const uint32_t* rows=nullptr) {
    const auto color=[&](uint32_t x,uint32_t z) {
        const uint32_t u=columns?columns[x]:(2*x+1)*image.width/(16*nx);
        const uint32_t v=rows?rows[z]:(2*z+1)*image.height/(16*nz);
        const auto* p=image.rgba.data()+4ull*(size_t(v)*image.width+u);
        return uint32_t(p[0])|(uint32_t(p[1])<<8)|(uint32_t(p[2])<<16)|0xff000000u;
    };
    c.rgba=0xffa7a6a2u;
    if(image.rgba.empty())return;
    c.normal|=(1u|NativeSolidCell::colorPatchFine)<<24;
    c.surface|=NativeSolidCell::ColorPatch<<24;
    c.emission=uint32_t(texels.size()/16+1);
    // Axis 1 colour charts use Z,X. Each 8x8 chart is four
    // consecutive 4x4 tiles, not a row-major array of 64 values.
    std::array<unsigned,3> sum{};
    const auto start=texels.size();
    texels.resize(start+64);
    auto* out=texels.data()+start;
    for(unsigned t=0;t<4;++t)for(unsigned v=0;v<4;++v)for(unsigned u=0;u<4;++u) {
        const auto rgba=color(8*x+4*(t/2)+v,8*z+4*(t%2)+u);
        *out++=rgba;
        for(int i=0;i<3;++i)sum[i]+=(rgba>>(8*i))&255u;
    }
    c.rgba=0xff000000u;
    for(int i=0;i<3;++i)c.rgba|=((sum[i]+32)/64)<<(8*i);
}

// Executed immediately after a successful immutable catalog decode.
// No waits, Vulkan handles, or pointers to a viewport are kept here.
inline std::shared_ptr<const NativeEarthCharts> prepareEarthCharts(
        const std::shared_ptr<const NativeEarthTile>& tile) {
    const uint32_t nx=tile->width-1,nz=tile->height-1;
    const auto& image=tile->imagery;
    if(tile->layout!=NativeEarthHeightLayout::GridVertices||!nx||!nz||
       nx%8||nz%8||nx>64||nz>64||!image.width||!image.height||
       image.width>8*nx||image.height>8*nz||image.rgba.size()!=4ull*image.width*image.height)return {};
    auto charts=std::make_shared<NativeEarthCharts>();
    charts->owner=tile;
    charts->revision=tile->revision;
    auto pixels=std::make_shared<std::vector<uint32_t>>();
    pixels->reserve(size_t(nx)*nz*64);
    charts->average.reserve(size_t(nx)*nz);
    std::array<uint32_t,512> xmap,ymap;
    for(uint32_t i=0;i<8*nx;++i)xmap[i]=(2*i+1)*image.width/(16*nx);
    for(uint32_t i=0;i<8*nz;++i)ymap[i]=(2*i+1)*image.height/(16*nz);
    for(uint32_t z=0;z<nz;z+=8)for(uint32_t x=0;x<nx;x+=8)
        for(uint32_t i=0;i<64;++i) {
            NativeSolidCell c{};
            earthChartColor(c,*pixels,image,x+i%8,z+i/8,nx,nz,xmap.data(),ymap.data());
            charts->average.push_back(c.rgba);
        }
    charts->texels=std::move(pixels);
    return charts;
}
}
}
