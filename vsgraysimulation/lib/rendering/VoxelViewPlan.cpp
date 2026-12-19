#include "VoxelViewPlan.h"
#include <algorithm>
#include <cmath>

namespace vsgraysim::render {

bool visibleVoxelPage(const std::array<double,16>& matrix,const VoxelPageBound& bound) {
    if(bound.radius<0.)return true;
    // Homogeneous Vulkan clip volume: -w..w in x/y and 0..w in z.
    constexpr std::array<std::array<double,4>,6> planes{{
        {1,0,0,1},{-1,0,0,1},{0,1,0,1},{0,-1,0,1},{0,0,1,0},{0,0,-1,1}}};
    for(const auto& plane:planes) {
        std::array<double,4> local{};
        for(size_t column=0;column<4;++column)
            for(size_t row=0;row<4;++row)local[column]+=plane[row]*matrix[4*column+row];
        const double d=local[3]+local[0]*bound.center[0]+local[1]*bound.center[1]+local[2]*bound.center[2];
        if(d < -bound.radius*std::hypot(local[0],local[1],local[2]))return false;
    }
    return true;
}

double voxelPageCoverage(const std::array<double,16>& matrix,const std::array<double,3>& eye,
                         const std::array<double,3>& minimum,const std::array<double,3>& maximum) {
    bool containsEye=true;
    for(size_t axis=0;axis<3;++axis) {
        if(minimum[axis]>maximum[axis])return 0.;
        containsEye&=eye[axis]>=minimum[axis]&&eye[axis]<=maximum[axis];
    }
    if(containsEye)return 1.;
    std::array<std::array<double,4>,8> corners{};
    for(size_t i=0;i<corners.size();++i) {
        const auto x=(i&1?maximum:minimum)[0];
        const auto y=(i&2?maximum:minimum)[1];
        const auto z=(i&4?maximum:minimum)[2];
        for(size_t row=0;row<4;++row)
            corners[i][row]=matrix[row]*x+matrix[row+4]*y+matrix[row+8]*z+matrix[row+12];
    }
    for(size_t axis=0;axis<3;++axis) {
        if(std::all_of(corners.begin(),corners.end(),[axis](const auto& p){return p[axis]>p[3];})||
           std::all_of(corners.begin(),corners.end(),[axis](const auto& p){return p[axis]<(axis==2?0.:-p[3]);}))return 0.;
    }
    std::array<double,2> low{1.,1.},high{-1.,-1.};
    for(const auto& p:corners) {
        if(p[3]<=1.e-5)return 1.;
        for(size_t i=0;i<low.size();++i) {
            const auto n=std::clamp(p[i]/p[3],-1.,1.);
            low[i]=std::min(low[i],n);
            high[i]=std::max(high[i],n);
        }
    }
    return .25*std::max(0.,high[0]-low[0])*std::max(0.,high[1]-low[1]);
}

void sortVoxelBatches(VoxelDrawBatch& batches) {
    // Preserve opaque order for coplanar terrain seams. The command recorder
    // merges consecutive pipeline/descriptor bindings across page ranges.
    std::stable_sort(batches.transparent.begin(),batches.transparent.end(),[](const auto& a,const auto& b) {
        return a.depth>b.depth;
    });
}

}
