#include <vsgraysim/terrain_runtime/Gravel.h>
#include <vsgraysim/terrain_runtime/TerrainRuntime.h>
#include <array>
#include <stdexcept>
using namespace vsgraysim::terrain;
int main(){
    std::array<uint8_t,9*7*4> image;
    image.fill(80);
    for(int i=0;i<63;++i)if(i%9>4)image[i*4]=image[i*4+1]=image[i*4+2]=224;
    const auto edge=image;
    resolveOrthoDetail(image,9,7);
    if(image!=edge)throw std::runtime_error("halo at hard edge");
    image[4*29]=image[4*29+1]=image[4*29+2]=89;
    resolveOrthoDetail(image,9,7);
    if(image[4*29]<=89 || image[4*29+3]!=80)throw std::runtime_error("lost detail or coverage");
    std::array<uint8_t,12> samples{0,0,255,128, 255,200,255,128, 42,100,83,128};
    std::array<uint8_t,8> mip{};
    reduceMaterial(samples,3,1,mip,2,CoverKind::Surface);
    if(mip[1]!=141||mip[4]!=42)throw std::runtime_error("roughness or partial edge");
    reduceMaterial(samples,3,1,mip,2,CoverKind::Clearance);
    if(mip[0]!=0||mip[1]!=0||mip[3]!=128)throw std::runtime_error("lost exclusion");

    for(int i=-4;i<=4;++i) {
        auto patch=gravel(i,3),again=gravel(i,3);
        if(patch.empty()||patch.size()!=again.size())throw std::runtime_error("unstable stone coverage");
        for(size_t j=0;j<patch.size();++j) {
            const auto& stone=patch[j];
            if(stone.x!=again[j].x||stone.z!=again[j].z||stone.x<i*4||stone.x>=(i+1)*4||
                stone.z<12||stone.z>=16||stone.radius>.086f)
                throw std::runtime_error("gravel left its patch");
        }
    }
}
