#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstdint>

namespace vsgraysim::earth::detail {

struct SolidSurfaceVertex {
    glm::dvec3 position,normal;
    glm::dvec2 uv;
};

// The input was already clipped to the parent voxel. Each of the three
// internal planes can add at most one vertex to its convex polygon.
inline void splitSolidTriangle(const std::array<SolidSurfaceVertex,3>& triangle,
                               const glm::dvec3& parentMin,double childSize,const auto& emit) {
    const auto centre=parentMin+glm::dvec3(childSize,childSize,childSize);
    std::array<uint32_t,3> sides{};
    for(size_t axis=0;axis<3;++axis) {
        const double low=std::min({triangle[0].position[axis],triangle[1].position[axis],triangle[2].position[axis]});
        const double high=std::max({triangle[0].position[axis],triangle[1].position[axis],triangle[2].position[axis]});
        // Give a wholly coplanar surface to the lower child only. Exact
        // endpoints of a split triangle can be shared, but not their area.
        sides[axis]=high<=centre[axis]?1u:low>=centre[axis]?2u:3u;
    }

    for(uint32_t index=0;index<8;++index) {
        const std::array<uint32_t,3> child{index&1u,(index>>1u)&1u,index>>2u};
        if(!(sides[0]&(1u<<child[0]))||!(sides[1]&(1u<<child[1]))||!(sides[2]&(1u<<child[2])))continue;
        std::array<SolidSurfaceVertex,6> polygon{};
        std::copy(triangle.begin(),triangle.end(),polygon.begin());
        size_t count=triangle.size();
        for(size_t axis=0;axis<3&&count>=3;++axis) {
            if(sides[axis]!=3u)continue;
            const double side=child[axis]==0u?-1.:1.;
            std::array<SolidSurfaceVertex,6> clipped{};
            size_t used=0;
            auto previous=polygon[count-1];
            double from=side*(previous.position[axis]-centre[axis]);
            for(size_t i=0;i<count;++i) {
                const auto& current=polygon[i];
                const double to=side*(current.position[axis]-centre[axis]);
                if((from<0.&&to>0.)||(from>0.&&to<0.)) {
                    const double t=std::clamp(from/(from-to),0.,1.);
                    SolidSurfaceVertex point{
                        previous.position+(current.position-previous.position)*t,
                        previous.normal+(current.normal-previous.normal)*t,
                        previous.uv+(current.uv-previous.uv)*t};
                    point.position[axis]=centre[axis];
                    clipped[used++]=point;
                }
                if(to>=0.)clipped[used++]=current;
                previous=current;
                from=to;
            }
            polygon=clipped;
            count=used;
        }
        for(size_t i=1;i+1<count;++i) {
            const auto face=glm::cross(polygon[i].position-polygon[0].position,
                                       polygon[i+1].position-polygon[0].position);
            if(glm::length(face)>childSize*childSize*1.e-14)
                emit(child,std::array{polygon[0],polygon[i],polygon[i+1]});
        }
    }
}

// Each recursive clip preserves the source position, normal and UV. Emit the
// final cell coordinate in the original parent voxel's subdivision grid.
template<class Emit>
void subdivideSolidTriangle(const std::array<SolidSurfaceVertex,3>& triangle,
                           const glm::dvec3& parentMin,double parentSize,uint32_t subdivision,
                           const Emit& emit,const std::array<uint32_t,3>& parentCell={}) {
    const double childSize=parentSize*.5;
    const uint32_t childSubdivision=subdivision/2;
    splitSolidTriangle(triangle,parentMin,childSize,[&](const auto& child,const auto& part) {
        const std::array cell{parentCell[0]+child[0]*childSubdivision,
            parentCell[1]+child[1]*childSubdivision,parentCell[2]+child[2]*childSubdivision};
        if(childSubdivision==1) {
            emit(cell,part);
            return;
        }
        const auto childMin=parentMin+childSize*glm::dvec3(child[0],child[1],child[2]);
        subdivideSolidTriangle(part,childMin,childSize,childSubdivision,emit,cell);
    });
}

}
