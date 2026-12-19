#include "MaterialMipImages.h"
#include <vsgraysim/earth/EmissionPack.h>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <vector>

namespace vsgraysim::render {
namespace {
enum class Channel {BaseColor,Normal,SurfaceProperties,Emission,Count};
constexpr auto color=size_t(Channel::BaseColor);
constexpr auto normal=size_t(Channel::Normal);
constexpr auto properties=size_t(Channel::SurfaceProperties);
constexpr auto emission=size_t(Channel::Emission);
using Pixel=std::array<uint8_t,4>;

Pixel bytes(uint32_t texel) {return std::bit_cast<Pixel>(texel);}
uint32_t word(Pixel pixel) {return std::bit_cast<uint32_t>(pixel);}

uint8_t quantize(float value) {
    return uint8_t(std::lround(std::clamp(value,0.f,1.f)*255.f));
}

const auto srgbTable=[] {
    std::array<float,256> values;
    for(size_t i=0;i<values.size();++i) {
        const auto v=float(i)/255.f;
        values[i]=v<=.04045f?v/12.92f:std::pow((v+.055f)/1.055f,2.4f);
    }
    return values;
}();

uint8_t encodeSrgb(float value) {
    const auto match=std::lower_bound(srgbTable.begin(),srgbTable.end(),value);
    auto index=std::min(size_t(match-srgbTable.begin()),srgbTable.size()-1);
    if(index&&value-srgbTable[index-1]<srgbTable[index]-value)--index;
    return uint8_t(index);
}

glm::vec3 direction(Pixel pixel) {
    if((pixel[0]==127||pixel[0]==128)&&(pixel[1]==127||pixel[1]==128)&&pixel[2]==255)return {0.f,0.f,1.f};
    const glm::vec3 raw{pixel[0]*(2.f/255.f)-1.f,pixel[1]*(2.f/255.f)-1.f,pixel[2]*(2.f/255.f)-1.f};
    const auto magnitude=glm::length(raw);
    return magnitude>.01f?raw/magnitude:glm::vec3(0.f,0.f,1.f);
}

struct Source {
    const NativeTexturePage* data=nullptr;
    std::vector<uint32_t> texels;
    bool present() const {return data!=nullptr;}
};
using Sources=std::array<Source,size_t(Channel::Count)>;
using Chains=std::array<std::vector<uint32_t>,size_t(Channel::Count)>;

struct Filter {
    const Sources& sources;
    bool hdr;
    glm::vec3 albedo{},normalSum{},radiance{};
    float ao=0.f,roughnessMoment=0.f,metal=0.f;

    void add(size_t index) {
        if(sources[color].present()) {
            const auto p=bytes(sources[color].texels[index]);
            albedo+=glm::vec3(srgbTable[p[0]],srgbTable[p[1]],srgbTable[p[2]]);
        }
        if(sources[normal].present())normalSum+=direction(bytes(sources[normal].texels[index]));
        if(sources[properties].present()) {
            const auto p=bytes(sources[properties].texels[index]);
            ao+=p[0]/255.f;
            const float rough=p[1]/255.f,alpha=rough*rough;
            roughnessMoment+=alpha*alpha;
            metal+=p[2]/255.f;
        }
        if(sources[emission].present()) {
            const auto texel=sources[emission].texels[index];
            const auto p=bytes(texel);
            const Pixel packed{uint8_t(texel),uint8_t(texel>>8),uint8_t(texel>>16),uint8_t(texel>>24)};
            const auto light=earth::readEmissionRgb(hdr?packed.data():p.data(),hdr);
            radiance+=glm::vec3(light.r,light.g,light.b);
        }
    }

    void append(Chains& out,float weight) const {
        const auto average=normalSum*weight;
        const auto length=std::min(1.f,glm::length(average));
        if(sources[color].present())out[color].push_back(word(
            {encodeSrgb(albedo.r*weight),encodeSrgb(albedo.g*weight),encodeSrgb(albedo.b*weight),255}));
        if(sources[normal].present()) {
            const auto unit=length>.01f?glm::normalize(average):glm::vec3(0.f,0.f,1.f);
            out[normal].push_back(word({quantize(unit.x*.5f+.5f),quantize(unit.y*.5f+.5f),
                                      quantize(unit.z*.5f+.5f),255}));
        }
        if(sources[properties].present()) {
            // GGX alpha is perceptual roughness squared. Add normal variation
            // to the mean alpha-squared, using the original footprint at each level.
            const float variance=sources[normal].present()?.5f*(1.f-length):0.f;
            const float rough=std::sqrt(std::sqrt(std::min(1.f,roughnessMoment*weight+variance)));
            out[properties].push_back(word({quantize(ao*weight),quantize(rough),quantize(metal*weight),255}));
        }
        if(sources[emission].present()) {
            const auto value=radiance*weight;
            out[emission].push_back(hdr?earth::packEmissionRgb({value.r,value.g,value.b}):
                word({quantize(value.r),quantize(value.g),quantize(value.b),255}));
        }
    }
};

}

MaterialMipImages makeMaterialMipImages(const MaterialSourcePages& images,uint32_t chartTexels,bool blended) {
    MaterialMipImages result{images};
    if(blended)return result;
    uint32_t width=0,height=0;
    Sources sources;
    bool hdr=false;
    for(size_t channel=0;channel<images.size();++channel) {
        auto* data=images[channel].get();
        if(!data)continue;
        const auto format=data->encoding;
        const bool expected=channel==color?format==NativeTextureEncoding::Srgb:
            format==NativeTextureEncoding::Linear||(channel==emission&&format==NativeTextureEncoding::Rgb9e5);
        if(!expected||!data->width||!data->height||data->width>32768||data->height>32768||
           data->rgba.size()!=size_t(data->width)*data->height*sizeof(uint32_t))return result;
        if(!width){width=data->width;height=data->height;}
        if(data->width!=width||data->height!=height)return result;
        if(channel==emission)hdr=format==NativeTextureEncoding::Rgb9e5;
        sources[channel].data=data;
    }
    if(width<2||height<2||(chartTexels&&(width%chartTexels||height%chartTexels)))return result;
    auto w=width,h=height,chart=chartTexels;
    size_t texelCount=size_t(w)*h;
    uint32_t levels=1;
    // Stop before any footprint can straddle adjacent atlas charts or drop an odd edge.
    while(w>=2&&h>=2&&!(w%2||h%2)&&(!chart||(chart>=4&&chart%2==0))) {
        w/=2;h/=2;chart/=2;
        texelCount+=size_t(w)*h;
        ++levels;
    }
    if(levels==1||texelCount>UINT32_MAX/sizeof(uint32_t))return result;
    for(const auto& image:images)if(image&&image->maximumMipLevels)
        levels=std::min(levels,image->maximumMipLevels);
    if(levels<2)return result;
    Chains chains;
    for(size_t channel=0;channel<sources.size();++channel)if(auto& source=sources[channel];source.present()) {
        source.texels.resize(size_t(width)*height);
        std::memcpy(source.texels.data(),source.data->rgba.data(),source.data->rgba.size());
        // Preserve exact alpha masks and packed transmission tags at their source scale.
        if((channel==color||channel==properties)&&std::any_of(source.texels.begin(),source.texels.end(),
            [](uint32_t pixel){return bytes(pixel)[3]!=255;}))return result;
        chains[channel].reserve(texelCount);
        chains[channel]=source.texels;
    }
    for(uint32_t level=1,side=2;level<levels;++level,side*=2) {
        const auto weight=1.f/(float(side)*float(side));
        for(uint32_t y=0;y<height;y+=side)for(uint32_t x=0;x<width;x+=side) {
            Filter filter{sources,hdr};
            for(uint32_t dy=0;dy<side;++dy)for(uint32_t dx=0;dx<side;++dx)
                filter.add(size_t(y+dy)*width+x+dx);
            filter.append(chains,weight);
        }
    }
    for(size_t channel=0;channel<images.size();++channel)if(images[channel]) {
        auto storage=std::make_shared<const std::vector<uint32_t>>(std::move(chains[channel]));
        result.full[channel]={storage,0,width,height,levels,images[channel]->encoding};
        result.coarse[channel]={storage,width*height,width/2,height/2,levels-1,images[channel]->encoding};
    }
    result.mipLevels=levels;
    return result;
}
}
