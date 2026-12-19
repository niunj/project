// Offline, same stb include paths as bake_surface_detail.cpp. Arguments: source and output directory.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <filesystem>
#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>
#include <vector>

namespace {
using Path=std::filesystem::path;
struct Map {
    int size=0;
    std::unique_ptr<unsigned char,decltype(&stbi_image_free)> pixels{nullptr,stbi_image_free};
    explicit Map(const Path& file) {
        int y,c;
        pixels.reset(stbi_load(file.c_str(),&size,&y,&c,3));
        if(!pixels||size!=y||(size!=1024&&size!=2048))throw std::runtime_error("Missing or bad chart "+file.string());
    }
    const unsigned char* operator()(int x,int y,int n)const {
        return pixels.get()+3*((y*size/n)*size+x*size/n);
    }
};
void bake(Path source,Path dest,std::string name,std::string channel,bool leaf=false) {
    auto path=[&](std::string map,std::string base){
        auto key=channel.empty()?base:channel+"_"+map;
        const bool fine=(leaf&&!channel.empty())||(channel=="bark"&&map=="nor_gl");
        return source/(name+"-"+key+(fine?"-2k.jpg":".jpg"));
    };
    Map color(path("diff","Diffuse")),normal(path("nor_gl","nor_gl")),rough(path("rough","Rough"));
    std::unique_ptr<Map> mask;
    if(leaf)mask=std::make_unique<Map>(path("alpha","Alpha"));
    std::unique_ptr<Map> needles;
    if(channel=="twig")needles=std::make_unique<Map>(source/(name+"-twig_mask.jpg"));
    int n=color.size;
    // Mips must average radiance weighted by coverage. Keeping black RGB
    // in cutouts without unpremultiplying at sample time darkens every tip.
    unsigned char lut[256][256];
    for(int a=0;a<256;++a)for(int i=0;i<256;++i) {
        double v=i/255.;
        double linear=(v<=.04045?v/12.92:std::pow((v+.055)/1.055,2.4))*a/255.;
        lut[a][i]=std::lround(255*(linear<=.0031308?linear*12.92:1.055*std::pow(linear,1/2.4)-.055));
    }
    std::vector<unsigned char> base(n*n*4),surface(n*n*4);
    for(int y=0;y<n;++y)for(int x=0;x<n;++x) {
        auto k=(y*n+x)*4;
        auto c=color(x,y,n),v=normal(x,y,n);

        base[k+3]=leaf?(*mask)(x,y,n)[0]:255;
        for(int i=0;i<3;++i)base[k+i]=lut[base[k+3]][c[i]];
        surface[k]=v[0];surface[k+1]=255-v[1];surface[k+2]=rough(x,y,n)[0];
        // A proxy for green lamina vs petiole, not a measured optical coefficient.
        surface[k+3]=needles?(*needles)(x,y,n)[0]:leaf?std::clamp(82+int(c[1])-c[2]+2*(int(c[1])-c[0]),0,245):0;
    }
    auto stem=name+"-"+(channel.empty()?"trunk":channel);
    for(auto maps:{std::pair{"-color.png",&base},std::pair{"-surface.png",&surface}}) {
        auto out=dest/(stem+maps.first);
        if(!stbi_write_png(out.c_str(),n,n,4,maps.second->data(),n*4))throw std::runtime_error(out.string());
    }
}
}
int main(int argc,char** argv) {
    if(argc==4){bake(argv[1],argv[2],argv[3],"",true);return 0;}
    if(argc!=3)return 2;
    std::filesystem::create_directories(argv[2]);
    for(auto name:{"island_tree_02","tree_small_02"}) {
        bake(argv[1],argv[2],name,"");
        bake(argv[1],argv[2],name,name==std::string("island_tree_02")?"branches":"branch");
        bake(argv[1],argv[2],name,"leaves",true);
    }
    for(auto part:{"bark","trunk_a","twig"})bake(argv[1],argv[2],"pine_tree_01",part,part==std::string("twig"));
}
