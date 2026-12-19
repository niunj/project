#include "MaterialMipImages.h"
#include <vsgraysim/earth/EmissionPack.h>
#include <bit>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {

void require(bool condition,const char* reason) {
    if(!condition)throw std::runtime_error(reason);
}

using namespace vsgraysim::render;
struct Pixel {uint8_t r,g,b,a;};
Pixel texel(const MaterialMipView& image,size_t index){
    return std::bit_cast<Pixel>(image.texels()[index]);
}
}
int main() try {
    constexpr uint32_t width=8,height=4;
    MaterialSourcePages source;
    for(size_t i=0;i<source.size();++i){
        auto page=std::make_shared<NativeTexturePage>();
        page->width=width;page->height=height;
        page->encoding=i==0?NativeTextureEncoding::Srgb:i==3?NativeTextureEncoding::Rgb9e5:NativeTextureEncoding::Linear;
        for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x){
            const uint8_t color=x<4?(x%2?255:0):64;
            const Pixel values[]={{color,color,color,255},x<4?Pixel{uint8_t(x%2?224:31),128,212,255}:Pixel{128,128,255,255},
                {230,51,uint8_t(x%2?255:0),255},std::bit_cast<Pixel>(vsgraysim::earth::packEmissionRgb({x%2?16.f:4.f,2.f,1.f}))};
            const auto bytes=std::bit_cast<std::array<uint8_t,4>>(values[i]);
            page->rgba.insert(page->rgba.end(),bytes.begin(),bytes.end());
        }
        source[i]=page;
    }
    const auto mips=makeMaterialMipImages(source,4,false);
    require(mips.mipLevels==2&&mips.full[0].texels().size()==40,"atlas mip dimensions");
    require(mips.full[3].levels==2&&mips.full[3].storage==mips.coarse[3].storage,"shared HDR mip chain");
    require(texel(mips.full[0],0).r==0&&texel(mips.full[0],1).r==255,"unchanged full resolution");
    require(texel(mips.coarse[0],0).r==188&&texel(mips.coarse[0],2).r==64,"linear sRGB filtering and chart boundaries");
    const auto n=texel(mips.coarse[1],0);
    require(n.r==128&&n.b==255,"normal mip is normalized after cancellation");
    const auto glossy=texel(mips.coarse[2],0),still=texel(mips.coarse[2],2);
    require(glossy.g>still.g&&still.g==51&&glossy.b==128&&glossy.r==230,"roughness variance and linear metalness");
    const auto hdr=mips.coarse[3].texels()[0];
    require(hdr==vsgraysim::earth::packEmissionRgb({10.f,2.f,1.f}),"HDR mip averages linear radiance");
    auto mask=std::make_shared<NativeTexturePage>(*source[2]);
    mask->rgba[3]=128;source[2]=mask;
    const auto masked=vsgraysim::render::makeMaterialMipImages(source,4,false);
    require(masked.mipLevels==1&&!masked.coarse[0]&&masked.source==source,"preserve transmission classification");
    const auto misaligned=vsgraysim::render::makeMaterialMipImages(source,3,false);
    require(misaligned.mipLevels==1&&!misaligned.coarse[0],"preserve unaligned atlas");
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
