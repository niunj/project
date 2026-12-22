#include <vsgraysim/procedural_world/Model.h>
#include <cmath>
#include <limits>
#include <stdexcept>
using namespace vsgraysim::procedural;
int main(){
    Hall site{{11,7,-4},36,12,5,0,{6,7,7,8}};
    auto parts=envelope(site);
    bool glass=false,foundation=false;
    for(const auto& part:parts){
        glass|=part.finish==Finish::Glazing;
        foundation|=part.finish==Finish::Concrete&&part.corners[0][1]<6.f;
    }
    if(!glass||!foundation)throw std::runtime_error("envelope not grounded");
    site.yawRadians=1.57079632679f;
    auto rotated=envelope(site);
    if(rotated.size()!=parts.size())throw std::runtime_error("orientation count");
    for(size_t i=0;i<parts.size();i++){
        auto p=parts[i].corners[2],q=rotated[i].corners[2];
        if(std::abs(q[0]-(11-(p[2]+4)))>.001||std::abs(q[2]-(-4+p[0]-11))>.001)
            throw std::runtime_error("rotation mismatch");
    }
    site.aprons[1]={4,4,3.f,std::vector<float>(25,6.f)};
    auto draped=envelope(site);
    size_t slabs=0;
    for(auto& patch:draped)if(patch.finish==Finish::Paving){
        ++slabs;
        for(auto p:patch.corners)if(std::abs(p[1]-6.038f)>.001f)throw std::runtime_error("floating pad");
    }
    if(slabs!=16)throw std::runtime_error("missing apron");
    site.aprons[1].heights.pop_back();
    try{envelope(site);throw std::runtime_error("truncated pad");}catch(const std::invalid_argument&){}
    site.width=0;
    try{envelope(site);throw std::runtime_error("zero width");}catch(const std::invalid_argument&){}
    for(auto kind:{Cover::Scree,Cover::Root,Cover::Firn}){
        Site s{{1,2,3},.3f,-.5f,.5f,kind,1234};
        auto a=groundCluster(s),b=groundCluster(s);
        if(a.empty()||a.size()!=b.size())throw std::runtime_error("cluster size");
        for(size_t i=0;i<a.size();i++)if(a[i].corners!=b[i].corners)throw std::runtime_error("seed");
        s.radius=std::numeric_limits<float>::quiet_NaN();
        try{groundCluster(s);throw std::runtime_error("nan");}catch(const std::invalid_argument&){}
    }
}
