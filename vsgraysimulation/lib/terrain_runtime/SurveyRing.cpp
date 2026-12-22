#include <vsgraysim/terrain_runtime/SurveyRing.h>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace vsgraysim::terrain {
std::vector<SurveyPoint> surveySide(unsigned side,unsigned columns,
    std::span<const float> distances,std::span<const float> heights) {
    if(side>=4||columns<3||columns>2049||distances.size()<2||distances.size()>1025||
       heights.size()!=columns*distances.size())throw std::invalid_argument("invalid survey grid extent");
    std::vector<SurveyPoint> grid(heights.size());
    float previous=0;
    for(size_t j=0;j<distances.size();++j) {
        float r=distances[j];
        if(!(r>previous&&r<=100000.f))throw std::invalid_argument("invalid survey distance");
        previous=r;
        for(unsigned i=0;i<columns;++i) {
            const auto k=j*columns+i;
            const float y=heights[k];
            if(!(std::abs(y)<30000.f))throw std::invalid_argument("invalid survey height");
            auto& p=grid[k].position;
            p[side<2?0:2]=side%2?r:-r;
            p[1]=y;
            p[side<2?2:0]=r*(2.f*float(i)/(columns-1)-1.f);
        }
    }
    for(size_t k=0;k<grid.size();++k) {
        const auto& a=grid[k%columns?k-1:k].position;
        const auto& b=grid[k%columns+1<columns?k+1:k].position;
        const auto& c=grid[k>=columns?k-columns:k].position;
        const auto& d=grid[k+columns<grid.size()?k+columns:k].position;
        float x=(b[1]-a[1])*(d[2]-c[2])-(b[2]-a[2])*(d[1]-c[1]);
        float y=(b[2]-a[2])*(d[0]-c[0])-(b[0]-a[0])*(d[2]-c[2]);
        float z=(b[0]-a[0])*(d[1]-c[1])-(b[1]-a[1])*(d[0]-c[0]);
        const float len=std::copysign(std::sqrt(x*x+y*y+z*z),y);
        if(!(std::abs(len)>1.e-9f))throw std::invalid_argument("degenerate survey ring");
        grid[k].normal={x/len,y/len,z/len};
    }
    return grid;
}
}
