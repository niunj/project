#include "Fields.h"

namespace vsgraysim::nature::detail {
namespace {
double turn(XZ a,XZ b,XZ c) {
    return (b.x-a.x)*(c.z-a.z)-(b.z-a.z)*(c.x-a.x);
}
bool crosses(XZ a,XZ b,XZ c,XZ d) {
    auto overlap=[](double a,double b,double c,double d){
        return std::max(std::min(a,b),std::min(c,d))<=std::min(std::max(a,b),std::max(c,d));
    };
    return overlap(a.x,b.x,c.x,d.x)&&overlap(a.z,b.z,c.z,d.z)&&
        turn(a,b,c)*turn(a,b,d)<=0&&turn(c,d,a)*turn(c,d,b)<=0;
}
}
void check(const WaterLayer& layer) {
    Profile p;
    p.water=layer.optics;
    validate(p);
    const auto& nodes=layer.nodes;
    const bool river=layer.optics.body==WaterBody::River;
    require(nodes.size()>=(river?2u:3u)&&nodes.size()<=4096,"invalid water outline size");
    const size_t edges=nodes.size()-river;
    double area=0;
    for(size_t i=0;i<nodes.size();++i) {
        const auto& a=nodes[i];
        require(finite(a.point)&&std::isfinite(a.level)&&std::isfinite(a.depth)&&a.depth>0&&
                std::isfinite(a.speed)&&std::isfinite(a.width)&&a.width>0,"invalid water node");
        if(!river)require(a.level==nodes[0].level&&a.depth==nodes[0].depth&&a.speed==0,
                         "closed water patch requires uniform level, depth and no stream velocity");
        if(i>=edges)continue;
        const auto b=nodes[(i+1)%nodes.size()].point;
        const double distance=std::hypot(b.x-a.point.x,b.z-a.point.z);
        require(std::isfinite(distance)&&distance>1.e-6,"degenerate water segment");
        area+=turn(nodes.front().point,a.point,b);
        for(size_t j=0;j+1<i;++j) {
            if(!river&&j==0&&i+1==edges)continue;
            require(!crosses(a.point,b,nodes[j].point,nodes[j+1].point),"self-intersecting water outline");
        }
    }
    if(!river)require(std::abs(area)>1.e-8,"empty water polygon");
}

std::optional<WaterHit> sampleWater(const WaterLayer& layer,XZ p) {
    const auto& nodes=layer.nodes;
    const bool river=layer.optics.body==WaterBody::River;
    bool inside=false;
    WaterHit hit{layer.id,layer.optics};
    double best=INFINITY;
    for(size_t i=0;i<nodes.size()-river;++i) {
        const auto& a=nodes[i];
        const auto& b=nodes[(i+1)%nodes.size()];
        const double dx=b.point.x-a.point.x,dz=b.point.z-a.point.z;
        const double x=p.x-a.point.x,z=p.z-a.point.z;
        if(!river&&(a.point.z>p.z)!=(b.point.z>p.z)&&x<dx*(z/dz))inside=!inside;
        const double t=std::clamp((x*dx+z*dz)/(dx*dx+dz*dz),0.,1.);
        const double distance=std::hypot(x-t*dx,z-t*dz);
        const double gap=river?distance-.5*std::lerp(a.width,b.width,t):distance;
        if(gap>=best)continue;
        best=gap;
        hit.level=std::lerp(a.level,b.level,t);
        hit.depth=std::lerp(a.depth,b.depth,t);
        hit.shoreDistance=std::abs(gap);
        const double speed=std::lerp(a.speed,b.speed,t)/std::hypot(dx,dz);
        hit.velocity={dx*speed,dz*speed};
    }
    if(river?best>0:(!inside&&best>1.e-8))return {};
    return hit;
}
}
