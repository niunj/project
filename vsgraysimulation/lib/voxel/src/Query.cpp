#include <vsgraysim/voxel/Grid.h>
#include <glm/geometric.hpp>
#include <cmath>
#include <limits>

namespace vsgraysim::voxel {
std::optional<Hit> Volume::raycast(glm::dvec3 origin,glm::dvec3 direction,double max_dist) const {
    const double length=glm::length(direction);
    if(!std::isfinite(glm::length(origin))||!std::isfinite(max_dist)||!std::isfinite(length)||length<1e-12||max_dist<0)return {};
    const auto ray=direction/length;
    const auto minimum=grid_.origin();
    const auto& dimensions=grid_.dimensions();
    const double stepM=grid_.cellSize();
    // Preserve half-open cell ownership, axis tie order and corner crossings.
    double entry=0.,exit=max_dist;int entryAxis=-1;
    for(int axis=0;axis<3;++axis) {
        const double lo=minimum[axis],hi=lo+dimensions[axis]*stepM;
        if(std::abs(ray[axis])<1e-14) {
            if(origin[axis]<lo || origin[axis]>=hi)return {};
            continue;
        }
        double near=(lo-origin[axis])/ray[axis],far=(hi-origin[axis])/ray[axis];
        if(near>far)std::swap(near,far);
        if(near>entry){entry=near;entryAxis=axis;}
        exit=std::min(exit,far);
        if(entry>exit)return {};
    }
    std::array<int,3> grid{},step{};glm::dvec3 next,delta;
    for(int axis=0;axis<3;++axis) {
        const double coordinate=std::clamp((origin[axis]+ray[axis]*entry-minimum[axis])/stepM,
                                           0.,double(dimensions[axis]));
        grid[axis]=int(std::floor(coordinate));
        if(ray[axis]<0 && std::abs(coordinate-std::round(coordinate))<1e-10)grid[axis]=int(std::round(coordinate))-1;
        grid[axis]=std::clamp(grid[axis],0,dimensions[axis]-1);
        step[axis]=ray[axis]>0?1:-1;
        if(std::abs(ray[axis])<1e-14)next[axis]=delta[axis]=std::numeric_limits<double>::infinity();
        else {
            next[axis]=(minimum[axis]+(grid[axis]+(step[axis]>0?1:0))*stepM-origin[axis])/ray[axis];
            delta[axis]=std::abs(stepM/ray[axis]);
        }
    }
    glm::dvec3 normal{0,0,0};if(entryAxis>=0)normal[entryAxis]=-step[entryAxis];
    double distance=entry;
    for(int iteration=0;iteration<dimensions[0]+dimensions[1]+dimensions[2]+3 && distance<=exit;++iteration) {
        if(occupied(grid[0],grid[1],grid[2])) return Hit{grid,distance,origin+ray*distance,normal};
        const double crossing=std::min({next.x,next.y,next.z});
        if(!std::isfinite(crossing)||crossing>exit)return {};
        normal={0,0,0};bool first=true;
        for(int axis=0;axis<3;++axis)if(std::abs(next[axis]-crossing)<1e-10*std::max(1.,std::abs(crossing))) {
            grid[axis]+=step[axis];next[axis]+=delta[axis];
            if(first){normal[axis]=-step[axis];first=false;}
            if(grid[axis]<0||grid[axis]>=dimensions[axis])return {};
        }
        distance=crossing;
    }
    return {};
}

std::optional<Hit> Volume::sweep(glm::dvec3 origin,glm::dvec3 direction,double radius,double max_distance) const {
    if(radius==0)return raycast(origin,direction,max_distance);
    const double length=glm::length(direction);
    if(!std::isfinite(glm::length(origin))||!std::isfinite(length)||length<1e-12||
       !std::isfinite(radius)||radius<0||!std::isfinite(max_distance)||max_distance<0)return {};
    const auto ray=direction/length,end=origin+ray*max_distance;
    const auto minimum=grid_.origin();
    const auto& dimensions=grid_.dimensions();
    const auto stepM=grid_.cellSize();
    int first[3],last[3];
    for(int a=0;a<3;++a) {
        double lo=(std::min(origin[a],end[a])-radius-minimum[a])/stepM;
        double hi=(std::max(origin[a],end[a])+radius-minimum[a])/stepM;
        if(hi<0||lo>dimensions[a])return {};
        first[a]=int(std::clamp(std::floor(lo),0.,double(dimensions[a]-1)));
        last[a]=int(std::clamp(std::floor(hi),0.,double(dimensions[a]-1)));
    }
    double best=max_distance;std::optional<Hit> found;
    for(int z=first[2];z<=last[2];++z)for(int y=first[1];y<=last[1];++y)for(int x=first[0];x<=last[0];++x) {
        if(!occupied(x,y,z))continue;
        const auto low=minimum+glm::dvec3(x,y,z)*stepM;
        const auto high=low+glm::dvec3(stepM,stepM,stepM);
        // Squared distance to a box is piecewise quadratic along the ray.
        // Split at box planes and solve for the first sphere contact exactly.
        std::array<double,8> cuts{0.,best};size_t count=2;
        for(int a=0;a<3;++a)if(std::abs(ray[a])>1e-14)
            for(double plane:{low[a],high[a]}) {
                double t=(plane-origin[a])/ray[a];if(t>0&&t<best)cuts[count++]=t;
            }
        for(size_t i=1;i<count;++i)
            for(size_t j=i;j&&cuts[j]<cuts[j-1];--j)std::swap(cuts[j],cuts[j-1]);
        for(size_t segment=0;segment+1<count;++segment) {
            const double from=cuts[segment],to=cuts[segment+1],mid=.5*(from+to);
            double A=0,B=0,C=-radius*radius;
            for(int a=0;a<3;++a) {
                double at=origin[a]+ray[a]*mid,offset;
                if(at<low[a])offset=origin[a]-low[a];
                else if(at>high[a])offset=origin[a]-high[a];else continue;
                A+=ray[a]*ray[a];B+=offset*ray[a];C+=offset*offset;
            }
            double contact=from;
            if(A*from*from+2*B*from+C>1e-12) {
                const double discriminant=B*B-A*C;
                if(A<1e-20||discriminant<0)continue;
                contact=(-B-std::sqrt(std::max(0.,discriminant)))/A;
                if(contact<from-1e-10||contact>to+1e-10)continue;
            }
            if(contact<=best) {
                best=std::clamp(contact,from,to);found=Hit{{x,y,z},best};
                auto& hit=found->point;auto& normal=found->normal;
                const auto centre=origin+ray*best;
                for(int a=0;a<3;++a)hit[a]=std::clamp(centre[a],low[a],high[a]);
                const auto offset=centre-hit;
                normal=glm::length(offset)>1e-12?glm::normalize(offset):-ray;
            }
            break;
        }
    }
    return found;
}

}
