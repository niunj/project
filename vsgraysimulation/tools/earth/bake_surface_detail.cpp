// Offline PBR detail packer. From the project root:
// c++ -std=c++20 -O2 -Ithird_party/assimp/contrib/stb -Ithird_party/openusd/pxr/imaging/hio/stb tools/earth/bake_surface_detail.cpp -o /tmp/pack
// /tmp/pack <directory with ID-{Diffuse,nor_gl,Rough}.jpg> <output.png>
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
constexpr int n=1024, pad=32, tile=n+2*pad, side=tile*2;
int index(int x,int y){return ((y+n)%n)*n+(x+n)%n;}
auto load(const std::filesystem::path& p,int channels){
    int w=0,h=0,c=0;
    std::unique_ptr<unsigned char,decltype(&stbi_image_free)> data(
        stbi_load(p.string().c_str(),&w,&h,&c,channels),stbi_image_free);
    if(!data||w!=n||h!=n)throw std::runtime_error("expected 1k texture: "+p.string());
    return data;
}
}
int main(int argc,char** argv)try{
    bool natural=argc==4&&std::string(argv[3])=="--natural";
    if(argc!=3&&!natural)throw std::runtime_error("expected source directory and output PNG [--natural]");
    std::vector<unsigned char> packed(side*side*4);
    int q=0;
    const std::vector<std::string> survey{"rock_face_03","brown_mud_dry","asphalt_02","concrete_floor_02"};
    const std::vector<std::string> biome{"brown_mud_rocks_01","grass_ground","gravel_ground_01","forest_ground_04"};
    for(const auto& id:natural?biome:survey){
        const auto base=std::filesystem::path(argv[1]);
        auto color=load(base/(id+"-Diffuse.jpg"),1);
        auto normal=load(base/(id+"-nor_gl.jpg"),3);
        auto rough=load(base/(id+"-Rough.jpg"),1);
        // Remove broad lighting and colour from the photographic sample.
        // Preserve the survey's own low frequencies and normalize residuals.
        std::vector<float> row(n*n),residual(n*n);
        constexpr int r=23;
        for(int y=0;y<n;++y)for(int x=0;x<n;++x){
            int sum=0;
            for(int i=-r;i<=r;++i)sum+=color.get()[index(x+i,y)];
            row[index(x,y)]=float(sum)/(2*r+1);
        }
        double energy=0;
        for(int y=0;y<n;++y)for(int x=0;x<n;++x){
            float sum=0;
            for(int j=-r;j<=r;++j)sum+=row[index(x,y+j)];
            float v=color.get()[index(x,y)]-sum/(2*r+1);
            residual[index(x,y)]=v;
            energy+=v*v;
        }
        const double gain=33./std::max(3.,std::sqrt(energy/(n*n)));
        for(int y=0;y<tile;++y)for(int x=0;x<tile;++x){
            const int k=index(x-pad,y-pad);
            auto* dst=packed.data()+4*((tile*(q/2)+y)*side+tile*(q%2)+x);
            dst[0]=std::clamp(std::lround(128+gain*residual[k]),0L,255L);
            dst[1]=normal.get()[3*k];
            dst[2]=255-normal.get()[3*k+1]; // +V points down in the chart
            dst[3]=rough.get()[k];
        }
        ++q;
    }
    if(!stbi_write_png(argv[2],side,side,4,packed.data(),side*4))throw std::runtime_error("cannot write atlas");
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
