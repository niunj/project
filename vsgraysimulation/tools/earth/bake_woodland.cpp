// Pack Poly Haven 1k diffuse, OpenGL normal and roughness maps into padded
// charts. Build with the two stb include paths used by bake_surface_detail.cpp.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
constexpr int size=512, border=16, stride=size+border*2, w=stride*3,h=stride*2;
using Bytes=std::vector<unsigned char>;
Bytes read(const std::filesystem::path& p) {
    int x,y,c;
    std::unique_ptr<unsigned char,decltype(&stbi_image_free)> data(
        stbi_load(p.c_str(),&x,&y,&c,3),stbi_image_free);
    if(!data||x!=1024||y!=1024)throw std::runtime_error("Invalid map "+p.string());
    return {data.get(),data.get()+x*y*3};
}
}
int main(int argc,char** argv)try{
    if(argc!=3)throw std::invalid_argument("source and destination directories required");
    const std::filesystem::path src(argv[1]),dst(argv[2]);
    Bytes color(w*h*3),material(w*h*4);
    int slot=0;
    for(std::string id:{"bark_willow","eucalyptus_bark","pine_bark","forest_leaves_03","shrub_01","shrub_03"}){
        auto rgb=read(src/(id+"-Diffuse.jpg")),normal=read(src/(id+"-nor_gl.jpg")),rough=read(src/(id+"-Rough.jpg"));
        for(int j=0;j<stride;j++)for(int i=0;i<stride;i++){
            const int out=(slot/3*stride+j)*w+slot%3*stride+i;
            float u=((i-border+size)%size+.5f)/size,v=((j-border+size)%size+.5f)/size;
            // Extract one lamina per chart, base to tip. Guard the margins
            // against the neighbouring leaves and stems in the source atlas.
            if(slot>=4){
                float t=std::clamp((j-border+.5f)/size,0.f,1.f);
                float s=std::clamp((i-border+.5f)/size,0.f,1.f)-.5f;
                float width=std::pow(std::max(0.f,std::sin(t*3.14159f)),.72f)*(1.2f-.46f*t);
                if(slot==4){u=.353f-.020f*t+s*.219f*width;v=.757f-.33f*t;}
                else {u=.179f-.027f*t+s*.225f*width;v=.591f-.264f*t;}
            }
            int x=std::clamp(int(1024*u),1,1023),y=std::clamp(int(1024*v),1,1023);
            auto sample=[&](const Bytes& b,int c){
                int k=(y*1024+x)*3+c;
                if(slot>=4)return int(b[k]);
                return (b[k]+b[k-3]+b[k-3072]+b[k-3075]+2)/4;
            };
            for(int c=0;c<3;c++)color[out*3+c]=sample(rgb,c);
            material[out*4]=sample(normal,0);
            material[out*4+1]=slot>=4?sample(normal,1):255-sample(normal,1);
            material[out*4+2]=sample(rough,0);
            // Relative lamina transmission proxy, never a measured optical coefficient.
            material[out*4+3]=slot>=4?std::clamp(2*sample(rgb,1)-60,54,235):255;
        }
        ++slot;
    }
    if(!stbi_write_png((dst/"woodland-color.png").c_str(),w,h,3,color.data(),3*w)||
       !stbi_write_png((dst/"woodland-material.png").c_str(),w,h,4,material.data(),4*w))
        throw std::runtime_error("write failed");
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
