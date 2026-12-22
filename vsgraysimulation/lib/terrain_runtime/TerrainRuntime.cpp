#include <vsgraysim/terrain_runtime/TerrainRuntime.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace vsgraysim::terrain {
namespace {
void validate(size_t bytes, uint32_t width, uint32_t height) {
    if(!width || !height || bytes%4 || bytes/4!=uint64_t(width)*height)
        throw std::invalid_argument("invalid terrain RGBA extent");
}
}
CoverSupport coverSupport(std::span<const uint8_t> rgba,uint32_t width,uint32_t height,
                          uint32_t x,uint32_t z,std::array<float,2> rangeM) {
    validate(rgba.size(),width,height);
    if(x>=width-1||z>=height-1||!std::isfinite(rangeM[0])||!std::isfinite(rangeM[1])||rangeM[1]<rangeM[0])
        throw std::invalid_argument("invalid cover support cell");
    const auto sample=[&](size_t i) {
        return rangeM[0]+(rangeM[1]-rangeM[0])*(256*rgba[i*4]+rgba[i*4+1])/65535.f;
    };
    const size_t i=size_t(z)*width+x;
    float a=sample(i),b=sample(i+1),c=sample(i+width),d=sample(i+width+1);
    return {{a,b,c,d},{b-a,d-c},{c-a,d-b}};
}

float CoverSupport::height(float u,float v)const {
    return std::lerp(std::lerp(y[0],y[1],u),std::lerp(y[2],y[3],u),v);
}

std::array<float,2> CoverSupport::gradient(float u,float v,float dx,float dz)const {
    if(!(dx>0&&dz>0))throw std::invalid_argument("invalid cover spacing");
    return {std::lerp(eastRise[0],eastRise[1],v)/dx,std::lerp(northRise[0],northRise[1],u)/dz};
}

float CoverSupport::mixedDerivative(float dx,float dz)const {
    if(!(dx>0&&dz>0))throw std::invalid_argument("invalid cover spacing");
    return (eastRise[1]-eastRise[0])/(dx*dz);
}

void resolveOrthoDetail(std::span<uint8_t> image, uint32_t width, uint32_t height) {
    validate(image.size(),width,height);
    if(width<5 || height<5)return;
    // A rolling five-row luminance buffer keeps the filter independent of
    // scan order. Do not sharpen across paint, building or chart boundaries.
    std::vector<int> rows(size_t(width)*5);
    for(size_t y=0;y<height;++y) {
        auto row=[&](size_t n){return rows.data()+(n%5)*width;};
        const auto* src=image.data()+y*width*4;
        int* current=row(y);
        for(size_t x=0;x<width;++x,src+=4)
            current[x]=(54*src[0]+183*src[1]+19*src[2]+128)>>8;
        if(y<4)continue;
        auto* p=image.data()+((y-2)*width+2)*4;
        auto *mid=row(y-2),*north=row(y-3),*south=row(y-1),*far=row(y-4);
        for(size_t x=2;x+2<width;++x,p+=4) {
            const int l=mid[x];
            int residual=0;
            for(int v:{mid[x-1],mid[x+1],north[x],south[x],mid[x-2],mid[x+2],far[x],current[x]}) {
                const int delta=l-v;
                residual+=delta*std::max(0,32-std::abs(delta));
            }
            const int shift=std::clamp(residual/320,-5,5);
            for(int c=0;c<3;++c)p[c]=uint8_t(std::clamp(int(p[c])+shift,0,255));
        }
    }
}

void reduceMaterial(std::span<const uint8_t> rgba,uint32_t width,uint32_t height,
                    std::span<uint8_t> output,uint32_t scale,CoverKind kind) {
    validate(rgba.size(),width,height);
    if(!scale)throw std::invalid_argument("zero terrain reduction");
    const size_t cols=1+(width-1)/scale, rows=1+(height-1)/scale;
    validate(output.size(),cols,rows);
    for(size_t y=0;y<rows;++y)for(size_t x=0;x<cols;++x) {
        uint64_t sum[4]{},count=0;
        uint8_t minimum[3]{255,255,255};
        for(size_t j=y*scale;j<std::min<size_t>(height,(y+1)*scale);++j)
            for(size_t i=x*scale;i<std::min<size_t>(width,(x+1)*scale);++i) {
                const auto* p=rgba.data()+4*(j*width+i);
                for(int c=0;c<4;++c)sum[c]+=p[c];
                if(kind==CoverKind::Clearance)
                    for(int c=0;c<3;++c)minimum[c]=std::min(minimum[c],p[c]);
                else if(kind==CoverKind::Surface)sum[1]+=int(p[1])*p[1]-p[1];
                ++count;
            }
        auto* to=output.data()+4*(y*cols+x);
        for(int c=0;c<4;++c) {
            if(kind==CoverKind::Clearance && c<3)to[c]=minimum[c];
            else if(kind==CoverKind::Surface && c==1)to[c]=uint8_t(std::lround(std::sqrt(double(sum[c])/count)));
            else to[c]=uint8_t((sum[c]+count/2)/count);
        }
    }
}
}
