#include "NativeDirectionalShadow.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace vsgraysim::render {
namespace {

using Vec=std::array<double,3>;

double dot(const Vec& a,const Vec& b) {return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
Vec cross(const Vec& a,const Vec& b) {
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}
Vec unit(Vec value) {
    const auto length=std::hypot(value[0],value[1],value[2]);
    if(!std::isfinite(length)||length<1.e-12)throw std::invalid_argument("degenerate directional shadow axis");
    for(auto& x:value)x/=length;
    return value;
}

Vec shadowLightAxis(const NativeVec3& direction,bool stablePages) {
    const auto light=unit({direction[0],direction[1],direction[2]});
    if(!stablePages)return light;
    // Sub-degree buckets keep immutable pages useful as the sun advances.
    // Lighting still uses its continuous solar direction. At 0.05 degrees
    // per bucket the angular approximation is within 0.025 degrees per axis.
    constexpr double step=std::numbers::pi/3600.;
    const double yaw=std::round(std::atan2(light[2],light[0])/step)*step;
    const double elevation=std::round(std::asin(std::clamp(light[1],-1.,1.))/step)*step;
    const double horizontal=std::cos(elevation);
    return {horizontal*std::cos(yaw),std::sin(elevation),horizontal*std::sin(yaw)};
}

}

NativeDirectionalShadow fitNativeDirectionalShadow(const NativeVoxelView& view,const NativeMatrix& inverse,
    const NativeVec3& directionToLight,uint32_t tileResolution,uint32_t pageGrid,bool nearCanopy) {
    if(!tileResolution||!pageGrid||pageGrid>tileResolution||tileResolution%pageGrid)
        throw std::invalid_argument("invalid directional shadow page dimensions");
    const bool stablePages=pageGrid>1;
    const auto light=shadowLightAxis(directionToLight,stablePages);
    const Vec eye{view.eye[0],view.eye[1],view.eye[2]};
    const auto forward=unit({view.viewProjection[3],view.viewProjection[7],view.viewProjection[11]});
    const auto right=unit(cross(light,std::abs(light[1])>.96?Vec{1,0,0}:Vec{0,1,0}));
    const auto up=cross(light,right);
    std::array<Vec,4> rays;
    for(uint32_t i=0;i<rays.size();++i) {
        const double x=(i&1u)?1.:-1.,y=(i&2u)?1.:-1.;
        const double w=inverse[3]*x+inverse[7]*y+inverse[15];
        for(size_t lane=0;lane<3;++lane)
            rays[i][lane]=inverse[lane]*x+inverse[4+lane]*y+inverse[12+lane]-eye[lane]*w;
        const auto projectedDistance=dot(rays[i],forward);
        if(std::abs(projectedDistance)>1.e-12)for(auto& lane:rays[i])lane/=projectedDistance;
        else rays[i]=forward;
    }

    NativeDirectionalShadow result;
    // At ground level a 140 m first split merges all the holes in a twig.
    // Use the same physical page pool and keep the far clip unchanged.
    if(nearCanopy)result.endsM={16.f,192.f,2400.f,24000.f};
    else result.endsM={140.f,720.f,4000.f,24000.f};
    result.pageGrid=pageGrid;result.right=right;result.up=up;
    double start=.1;
    for(size_t cascade=0;cascade<result.clip.size();++cascade) {
        const double end=result.endsM[cascade];
        Vec centre{};
        for(const auto& ray:rays)for(size_t axis=0;axis<3;++axis)centre[axis]+=(start+end)*ray[axis]/8.;
        double radius=0.;
        for(const auto& ray:rays)for(const auto depth:{start,end}) {
            const Vec offset{ray[0]*depth-centre[0],ray[1]*depth-centre[1],ray[2]*depth-centre[2]};
            radius=std::max(radius,std::hypot(offset[0],offset[1],offset[2]));
        }
        // A half-page shift must remain inside the guard, in addition to
        // leaving space for the filter and cascade blend at the border.
        const double snapGuard=stablePages?double(pageGrid)/(pageGrid-1):1.;
        radius=std::max(2.,2.*std::ceil(radius*1.03*snapGuard/2.));
        for(size_t i=0;i<3;++i)centre[i]+=eye[i];
        const double texel=2.*radius/tileResolution;
        const auto snapped=[&](const Vec& axis){return std::round(dot(axis,centre)/texel)*texel;};
        double x=snapped(right),y=snapped(up),floor=dot(light,centre)-radius;
        double span=2.*radius+std::max(1600.,2.*radius);
        const auto pageSpan=2.*radius/pageGrid;
        result.pageSizeM[cascade]=pageSpan;
        if(stablePages) {
            auto& origin=result.pageOrigin[cascade];
            origin={std::llround(dot(right,centre)/pageSpan-pageGrid*.5),
                    std::llround(dot(up,centre)/pageSpan-pageGrid*.5)};
            x=(double(origin[0])+pageGrid*.5)*pageSpan;
            y=(double(origin[1])+pageGrid*.5)*pageSpan;
            // A depth slab can encompass a regional flyover without
            // invalidating otherwise identical physical shadow pages.
            const auto depthStep=std::max(512.,2.*pageSpan);
            floor=std::floor((floor-depthStep)/depthStep)*depthStep;
            span+=3.*depthStep;
        }
        // Include offscreen casters farther along the light direction than
        // the receiver sphere. Depth increases toward the sun (reverse Z).
        auto& matrix=result.clip[cascade];
        for(size_t i=0;i<3;++i) {
            matrix[4*i]=float(right[i]/radius);matrix[4*i+1]=float(up[i]/radius);
            matrix[4*i+2]=float(light[i]/span);matrix[4*i+3]=0.f;
        }
        matrix[12]=float(-x/radius);matrix[13]=float(-y/radius);
        matrix[14]=float(-floor/span);matrix[15]=1.f;
        auto& slice=result.viewSlices[cascade];
        for(size_t lane=0;lane<3;++lane) {
            const Vec row{matrix[lane],matrix[4+lane],matrix[8+lane]};
            slice.origin[lane]=dot(row,eye)+matrix[12+lane];
            slice.rayLow[lane]=slice.rayHigh[lane]=dot(row,rays.front());
            for(const auto& ray:rays) {
                const auto slope=dot(row,ray);
                slice.rayLow[lane]=std::min(slice.rayLow[lane],slope);
                slice.rayHigh[lane]=std::max(slice.rayHigh[lane],slope);
            }
        }
        start=end*.80; // receiver overlap used by the cross-cascade filter
    }
    return result;
}

NativeMatrix nativeDirectionalShadowPage(const NativeDirectionalShadow& shadow,uint32_t cascade,uint32_t x,uint32_t y,
    double gutterInPages) {
    if(cascade>=shadow.clip.size()||x>=shadow.pageGrid||y>=shadow.pageGrid||
       !std::isfinite(gutterInPages)||gutterInPages<0.||!(shadow.pageSizeM[cascade]>0.))
        throw std::invalid_argument("invalid directional shadow page");
    const auto scale=2./(1.+2.*gutterInPages);
    const auto worldScale=scale/shadow.pageSizeM[cascade];
    auto matrix=shadow.clip[cascade];
    for(size_t axis=0;axis<3;++axis) {
        matrix[4*axis]=float(shadow.right[axis]*worldScale);
        matrix[4*axis+1]=float(shadow.up[axis]*worldScale);
    }
    matrix[12]=float(-(double(shadow.pageOrigin[cascade][0])+x+.5)*scale);
    matrix[13]=float(-(double(shadow.pageOrigin[cascade][1])+y+.5)*scale);
    return matrix;
}

}
