#include <vsgraysim/vegetation_runtime/CrownTransport.h>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace vsgraysim::vegetation {
namespace {
constexpr float turn=2*std::numbers::pi_v<float>;
using Vec=std::array<float,3>;
float dot(Vec a,Vec b){return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
}
CrownTransport::Sample CrownTransport::sample(const Vec& d)const {
    float a=std::atan2(d[2],d[0])*(azimuths/turn);
    if(a<0)a+=azimuths;
    const float y=std::clamp(d[1]/std::sqrt(std::max(1.e-16f,dot(d,d))),0.f,1.f)*(levels-1);
    const int row=std::min(int(y),levels-2),col=int(a);
    auto read=[&](const Field& field){
        auto slice=[&](int i){
            return std::lerp(field[i*azimuths+col%azimuths],field[i*azimuths+(col+1)%azimuths],a-col);
        };
        return std::lerp(slice(row),slice(row+1),y-row);
    };
    return {read(direct),read(scattered)};
}

CrownTransport CrownTransport::bake(const CrownVolume& receiver,std::span<const CrownVolume> neighbours) {
    static const auto rays=[]{
        std::array<Vec,azimuths*levels> r{};
        for(int j=0;j<levels;++j)for(int i=0;i<azimuths;++i){
            float y=float(j)/(levels-1),h=std::sqrt(1.f-y*y),phi=i*(turn/azimuths);
            r[j*azimuths+i]={h*std::cos(phi),y,h*std::sin(phi)};
        }
        return r;
    }();
    CrownTransport result;
    // Optical depth of a chord through a porous ellipsoid. Scale by its
    // light path relative to the crown's vertical diameter. Species presets
    // are visual coefficients, not calibrated spectral measurements.
    Field depth{},weighted{};
    for(const auto& n:neighbours){
        Vec origin{},inv{};
        for(int k=0;k<3;++k){
            inv[k]=1.f/std::max(.05f,n.radii[k]);
            origin[k]=(receiver.center[k]-n.center[k])*inv[k];
        }
        const float c=dot(origin,origin)-1.f;
        float tissue=speciesLibrary.at(size_t(n.species)).material[2];
        const float extinction=(1.42f-.72f*tissue)*.5f*inv[1];
        for(size_t i=0;i<rays.size();++i){
            const Vec ray{rays[i][0]*inv[0],rays[i][1]*inv[1],rays[i][2]*inv[2]};
            const float a=dot(ray,ray),b=dot(origin,ray),disc=b*b-a*c;
            if(disc<=0|| (b>=0&&c>=0))continue;
            const float root=std::sqrt(disc);
            const float chord=std::max(0.f,(-b+root)-std::max(0.f,-b-root))/a;
            float tau=chord*extinction;
            depth[i]+=tau;
            weighted[i]+=tau*(.17f+.22f*tissue);
        }
    }
    // Cosine weighted sky integral in elevation sine, with trapezoidal end weights.
    float sky=0,total=0;
    for(size_t i=0;i<depth.size();++i){
        const float gap=std::exp(-depth[i]);
        const float w=weighted[i]/std::max(1.e-8f,depth[i]);
        const float escape=.5f*(1.f+gap);
        const float scatter=(1.f-gap)*w*escape/(1.f-w*(1.f-escape));
        result.direct[i]=gap;
        result.scattered[i]=scatter;
        const int row=i/azimuths;
        const float weight=row*(row==levels-1?.5f:1.f);
        sky+=weight*(gap+scatter);total+=weight;
    }
    result.sky=sky/total;
    return result;
}
}
