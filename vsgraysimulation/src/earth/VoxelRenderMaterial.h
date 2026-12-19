#pragma once
#include "../../lib/voxel_assets/AssetStream.h"


#include <algorithm>
#include <array>
#include <cmath>

namespace vsgraysim::earth::detail {

using assets::TextureEncoding;

// Base and emissive input images use their authored transfer function.
// A base atlas stores sRGB bytes. Other atlas channels store linear data.
inline uint8_t srgbByte(double linear) {
    linear=std::clamp(linear,0.,1.);
    const double encoded=linear<=.0031308?12.92*linear:1.055*std::pow(linear,1/2.4)-.055;
    return uint8_t(std::lround(255*encoded));
}

inline uint8_t unormByte(double value) {
    return uint8_t(std::lround(255*std::clamp(value,0.,1.)));
}

inline glm::vec4 sampleRenderTexture(const assets::Image* image,glm::vec2 uv,TextureEncoding encoding) {
    if(!image)return {1,1,1,1};
    static const auto linear=[] {
        std::array<double,256> values{};
        for(size_t i=0;i<values.size();++i){
            const double c=i/255.;
            values[i]=c<=.04045?c/12.92:std::pow((c+.055)/1.055,2.4);
        }
        return values;
    }();
    const int width=int(image->width),height=int(image->height);
    const double x=(uv.x-std::floor(uv.x))*width-.5,y=(uv.y-std::floor(uv.y))*height-.5;
    const int ix=int(std::floor(x)),iy=int(std::floor(y));
    const double fx=x-ix,fy=y-iy;
    glm::vec4 value{};
    for(int dy=0;dy<2;++dy)for(int dx=0;dx<2;++dx){
        const auto* pixel=image->rgba.data()+4ull*(((iy+dy+height)%height)*width+(ix+dx+width)%width);
        const float weight=float((dx?fx:1-fx)*(dy?fy:1-fy));
        for(int c=0;c<4;++c)
            value[c]+=float(encoding==TextureEncoding::Srgb&&c<3?linear[pixel[c]]:pixel[c]/255.)*weight;
    }
    return value;
}

inline glm::dvec3 applySourceNormal(glm::dvec3 n,glm::dvec3 e0,glm::dvec3 e1,
                                  glm::vec2 uv0,glm::vec2 uv1,glm::vec4 texel,
                                  glm::vec4 authored,float strength) {
    glm::dvec3 t(authored.x,authored.y,authored.z);
    double sign=authored.w<0?-1.:1.;
    if(authored.w==0.f){
        const double determinant=double(uv0.x)*uv1.y-double(uv0.y)*uv1.x;
        const double uvScale=std::max(glm::dot(uv0,uv0),glm::dot(uv1,uv1));
        if(std::abs(determinant)<=uvScale*1e-8)return n;
        sign=determinant<0?-1.:1.;
        t=(e0*double(uv1.y)-e1*double(uv0.y))*sign;
    }
    t-=n*glm::dot(t,n);
    if(glm::length(t)<1e-12)return n;
    t=glm::normalize(t);
    const auto b=glm::cross(n,t)*sign;
    const auto mapped=(t*(texel.x*2.-1.)+b*(texel.y*2.-1.))*double(strength)+n*(texel.z*2.-1.);
    return glm::length(mapped)>1e-8?glm::normalize(mapped):n;
}

}
