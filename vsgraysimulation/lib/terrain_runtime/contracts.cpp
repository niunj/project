#include <vsgraysim/terrain_runtime/SurveyRing.h>
#include <vsgraysim/terrain_runtime/Gravel.h>
#include <vsgraysim/terrain_runtime/TerrainRuntime.h>
#include <array>
#include <stdexcept>
using namespace vsgraysim::terrain;
int main(){
    std::array<uint8_t,16> chart{0,0,0,0, 0,2,0,0, 0,3,0,0, 0,9,0,0};
    auto cell=coverSupport(chart,2,2,0,0,{0,65535});
    if(cell.height(.5f,.5f)!=3.5f||cell.gradient(.5f,.5f,2,4)!=std::array<float,2>{2,1.25f}||
        cell.mixedDerivative(2,4)!=.5f)throw std::runtime_error("invalid bilinear support");
    try{coverSupport(chart,2,2,1,0,{0,1});throw std::runtime_error("missing halo accepted");}
    catch(const std::invalid_argument&){}
    const std::array<float,3> radii{10,12,18};
    const std::array<float,9> flat{};
    for(unsigned s=0;s<4;++s) {
        auto g=surveySide(s,3,radii,flat);
        if(g[0].position[s<2?0:2]!=(s%2?10:-10)||g.back().normal[1]!=1.f)
            throw std::runtime_error("survey orientation");
        auto next=surveySide(s<2?2:0,3,radii,flat);
        if(g[0].position!=next[s%2?2:0].position)throw std::runtime_error("survey corner");
    }
    try {surveySide(0,3,std::array<float,3>{10,10,12},flat);throw std::runtime_error("repeated radius");}
    catch(const std::invalid_argument&){}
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
    reduceMaterial(samples,3,1,mip,2,CoverKind::LinearCoverage);
    if(mip!=std::array<uint8_t,8>{128,100,255,128,42,100,83,128})
        throw std::runtime_error("linear survey coverage must preserve snow fraction");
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
