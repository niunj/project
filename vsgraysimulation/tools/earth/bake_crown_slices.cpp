// Compile directional depth slices from the exact same TR01 trunks and foliage.
// Each chart holds five world-locked slabs, not a camera-facing billboard.
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#include <vsgraysim/vegetation_runtime/TreePart.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
using namespace vsgraysim::vegetation;

namespace {
using Path=std::filesystem::path;
// An odd count puts the trunk axis inside a slab rather than on a seam.
constexpr int slabs=5,edge=400,gutter=8,span=edge-2*gutter,width=slabs*edge,height=3*edge;
using RGBA=std::array<unsigned char,4>;
struct Asset {
    int size;
    std::unique_ptr<unsigned char,decltype(&stbi_image_free)> data{nullptr,stbi_image_free};
    explicit Asset(Path p){
        int y,c;
        data.reset(stbi_load(p.c_str(),&size,&y,&c,4));
        if(!data||size!=y)throw std::runtime_error(p.string());
    }
};
struct Vertex { float p[3], uv[2],access; };
struct Bake {
    std::vector<RGBA> image=std::vector<RGBA>(width*height),material=image;
    std::vector<float> depth=std::vector<float>(width*height,-10);
    void add(const Path& mesh,const Path& map,bool foliage,bool extra=false){
        std::ifstream file(mesh,std::ios::binary);
        auto page=readTreePart(file);
        Asset color(map);
        std::vector<Vertex> points;
        for(auto& v:page.vertices) {
            const float k=extra?-.84f:1.f;
            points.push_back({{.5f+k*v[0]/30000.f,(v[1]/30000.f*(extra?.90f:1.f)+.025f)/1.025f,.5f+k*v[2]/30000.f},
                {v[6]/4096.f,v[7]/4096.f},std::clamp(std::hypot(float(v[3]),float(v[4]),float(v[5]))/15000.f-1.f,0.f,1.f)});
        }
        for(size_t i=0;i<page.indices.size();i+=3) {
            auto& a=points[page.indices[i]];
            auto& b=points[page.indices[i+1]];
            auto& c=points[page.indices[i+2]];
            for(int axis=0;axis<3;++axis) {
                int u=(axis+1)%3,v=(axis+2)%3;
                float x=a.p[u]*span,y=a.p[v]*span;
                float dx=(b.p[u]-a.p[u])*span,dy=(b.p[v]-a.p[v])*span;
                float ex=(c.p[u]-a.p[u])*span,ey=(c.p[v]-a.p[v])*span;
                float det=dx*ey-dy*ex;
                if(std::abs(det)<1.e-6f)continue;
                int left=std::max(0,int(x+std::min({0.f,dx,ex}))),right=std::min(span-1,int(x+std::max({0.f,dx,ex})));
                int top=std::max(0,int(y+std::min({0.f,dy,ey}))),bottom=std::min(span-1,int(y+std::max({0.f,dy,ey})));
                for(int j=top;j<=bottom;++j)for(int k=left;k<=right;++k){
                    float t=((k+.5f-x)*ey-(j+.5f-y)*ex)/det,s=(dx*(j+.5f-y)-dy*(k+.5f-x))/det;
                    if(t<0||s<0||s+t>1)continue;
                    auto interp=[&](float A,float B,float C){return A+(B-A)*t+(C-A)*s;};
                    float z=interp(a.p[axis],b.p[axis],c.p[axis]);
                    int layer=std::clamp(int(z*slabs),0,slabs-1);
                    int id=(axis*edge+gutter+j)*width+layer*edge+gutter+k;
                    if(z<=depth[id])continue;
                    auto texel=[&](unsigned l){
                        float q=interp(a.uv[l],b.uv[l],c.uv[l]);
                        return std::min(color.size-1,int((q-std::floor(q))*color.size));
                    };
                    auto src=color.data.get()+4*(texel(1)*color.size+texel(0));
                    if(src[3]<100)continue;
                    depth[id]=z;
                    std::copy_n(src,4,image[id].begin());
                    auto access=std::clamp(interp(a.access,b.access,c.access),0.f,1.f);
                    material[id]={128,128,static_cast<unsigned char>(255*access),static_cast<unsigned char>(foliage?255:0)};
                }
            }
        }
    }
    void save(Path dest) {
        TreePart part;
        for(int i=0;i<3;++i)for(int layer=0;layer<slabs;++layer) {
            // Tessellate slices for wind and exact matching of the crown-base warp.
            int first=part.vertices.size();
            for(int y=0;y<=4;++y)for(int x=0;x<=4;++x) {
                float p[3];p[i]=(layer+.5f)/slabs;p[(i+1)%3]=x*.25f;p[(i+2)%3]=y*.25f;
                auto q=[](float n){return int16_t(std::round(n*30000));};
                float a=p[0]-.5f,b=p[1]*1.025f-.025f,c=p[2]-.5f;
                float r=.82f/std::hypot(a,b-.50f,c);
                part.vertices.push_back({q(a),q(b),q(c),q(a*r),q((b-.50f)*r),q(c*r),
                    int16_t((layer*edge+gutter+x*span/4)*4096/width),
                    int16_t((i*edge+gutter+y*span/4)*4096/height)});
                if(x&&y){
                    unsigned j=first+y*5+x;
                    part.indices.insert(part.indices.end(),{j-6,j-5,j,j-6,j,j-1});
                }
            }
        }
        std::ofstream out(dest.string()+".tree",std::ios::binary);
        uint32_t header[]={0x31305254u,uint32_t(part.vertices.size()),uint32_t(part.indices.size())};
        out.write(reinterpret_cast<char*>(header),12);
        out.write(reinterpret_cast<char*>(part.vertices.data()),part.vertices.size()*16);
        out.write(reinterpret_cast<char*>(part.indices.data()),part.indices.size()*4);
        if(!out||!stbi_write_png((dest.string()+"-color.png").c_str(),width,height,4,image.data(),width*4)||
           !stbi_write_png((dest.string()+"-surface.png").c_str(),width,height,4,material.data(),width*4))
            throw std::runtime_error("cannot write crown slices");
    }
};
}
int main(int argc,char** argv) {
    if(argc<5||(argc-2)%3)return 2;
    Bake bake;
    for(int i=2;i<argc;i+=3)
        bake.add(argv[i],argv[i+1],argv[i+2][0]=='1',argv[i+2][1]=='x');
    bake.save(argv[1]);
}
