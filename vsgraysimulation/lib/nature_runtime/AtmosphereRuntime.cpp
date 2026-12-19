#include <vsgraysim/nature/EnvironmentSystems.h>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace vsgraysim::nature {
namespace {
constexpr double radius=6371000., top=100000.;
constexpr double rayleigh[]={5.802e-6,13.558e-6,33.1e-6},ozone[]={.650e-6,1.881e-6,.085e-6};
constexpr double mie=4.444e-6, scatter=3.996e-6;
double sq(double x){return x*x;}
double distance(double r,double mu,double boundary) {
    const double delta=sq(boundary)-r*r*(1-mu*mu);
    return -r*mu+(boundary<radius+top?-1.:1.)*std::sqrt(std::max(0.,delta));
}
Spectrum density(double h) {
    return {float(std::exp(-h/8500)),float(std::exp(-h/1200)),
            float(.26*(h>=10000&&h<=47000)+.47*(h>=17000&&h<=33000)),0};
}
AtmosphereRuntime integrate() {
    AtmosphereRuntime a;
    for(int y=0;y<24;++y)for(int x=0;x<32;++x) {
        const double r=radius+top*sq(y/23.),mu=sq(x/31.),end=distance(r,mu,radius+top);
        auto& column=a.columns[y*32+x];
        for(int i=0;i<128;++i) {
            const double start=end*sq(i/128.),stop=end*sq((i+1)/128.),t=.5*(start+stop);
            const auto d=density(std::sqrt(r*r+t*(2*r*mu+t))-radius);
            for(int c=0;c<3;++c)column[c]+=float((stop-start)*d[c]);
        }
    }
    // Integrate incident single scattering and the return probability of an
    // isotropic unit source over equal solid angles. Sum higher orders by closure.
    for(int y=0;y<16;++y)for(int x=0;x<24;++x) {
        const double r=radius+top*sq(y/15.),sun=-.25+1.25*x/23.;
        constexpr int directions=48;
        double sum[3]{},response[3]{};
        for(int i=0;i<directions;++i) {
            const double mu=(2.*i+1)/directions-1;
            const double phase=mu*sun+std::sqrt(std::max(0.,(1-mu*mu)*(1-sun*sun)))*std::cos(i*2.39996323);
            const bool land=mu<0 && r*r*(1-mu*mu)<radius*radius;
            const double end=distance(r,mu,land?radius:radius+top);
            double tr[3]{1,1,1};
            for(int j=0;j<24;++j) {
                const double lo=end*sq(j/24.),hi=end*sq((j+1)/24.),t=(lo+hi)*.5;
                const double local=std::sqrt(r*r+t*(2*r*mu+t)),h=local-radius;
                const double light=(r*sun+t*phase)/local;
                const auto d=density(h);
                const auto column=a.upward(h,light);
                for(int c=0;c<3;++c) {
                    const double k=d[0]*rayleigh[c]+d[1]*mie+d[2]*ozone[c];
                    const double loss=-std::expm1(-k*(hi-lo));
                    const double weight=tr[c]*loss/std::max(1e-20,k);
                    const double beam=light>0?std::exp(-column[0]*rayleigh[c]-column[1]*mie-column[2]*ozone[c]):0.;
                    sum[c]+=weight*beam*(d[0]*rayleigh[c]*.75*(1+phase*phase)+d[1]*scatter)/(4*std::numbers::pi);
                    response[c]+=weight*(d[0]*rayleigh[c]+d[1]*scatter);
                    tr[c]*=1-loss;
                    if(land&&j==23)sum[c]+=tr[c]*.14*beam*std::max(0.,light)/std::numbers::pi;
                }
            }
        }
        for(int c=0;c<3;++c)a.diffuse[y*24+x][c]=float(sum[c]/std::max(.05*directions,directions-response[c]));
    }
    return a;
}
}
Spectrum AtmosphereRuntime::upward(float h,float mu) const {
    float u=31*std::sqrt(std::clamp(mu,0.f,1.f)),v=23*std::sqrt(std::clamp(h/float(top),0.f,1.f));
    int x=std::min(30,int(u)),y=std::min(22,int(v)),i=y*32+x;
    Spectrum result{};
    for(int c=0;c<3;++c)result[c]=std::lerp(std::lerp(columns[i][c],columns[i+1][c],u-x),
        std::lerp(columns[i+32][c],columns[i+33][c],u-x),v-y);
    return result;
}
const AtmosphereRuntime& AtmosphereRuntime::earth() {
    static const auto table=integrate();
    return table;
}
}
