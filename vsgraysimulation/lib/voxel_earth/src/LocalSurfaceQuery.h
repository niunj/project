#pragma once
#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/earth/EmissionEncoding.h>
#include <algorithm>
#include <cmath>

namespace vsgraysim::earth::local_surface {
struct Entity {
    const VoxelSceneObject* object=nullptr;
    vsg::dmat4 pose,inverse;
    vsg::dbox worldBounds;
    vsg::vec4 tint;
};
struct Hit {
    const Entity* entry=nullptr;
    vsg::dvec3 position,normal;
    vsg::vec4 albedo;
    vsg::vec3 emission;
};

inline vsg::dvec3 direction(const vsg::dmat4& matrix,const vsg::dvec3& ray) {
    const auto p=matrix*vsg::dvec4(ray,0.);
    return {p.x,p.y,p.z};
}
inline vsg::dbox worldBounds(const VoxelBounds& box,const vsg::dmat4& pose) {
    vsg::dbox result;
    for(int x:{0,1})for(int y:{0,1})for(int z:{0,1})
        result.add(pose*vsg::dvec3(x?box.max.x:box.min.x,y?box.max.y:box.min.y,z?box.max.z:box.min.z));
    return result;
}
inline bool overlaps(const vsg::dbox& a,const vsg::dbox& b) {
    for(int i=0;i<3;++i)
        if(a.max[i]<b.min[i]||a.min[i]>b.max[i])return false;
    return a.valid()&&b.valid();
}
inline bool rayOverlaps(const vsg::dbox& box,const vsg::dvec3& start,const vsg::dvec3& ray,double stop) {
    double begin=0.;
    for(int i=0;i<3;++i) {
        if(std::abs(ray[i])<1.e-12) {
            if(start[i]<box.min[i]||start[i]>box.max[i])return false;
            continue;
        }
        const double a=(box.min[i]-start[i])/ray[i], b=(box.max[i]-start[i])/ray[i];
        begin=std::max(begin,std::min(a,b));
        stop=std::min(stop,std::max(a,b));
        if(stop<begin)return false;
    }
    return true;
}
inline vsg::vec4 tint(const VoxelSceneObject& object) {
    const auto rgba=object.material.at("color_rgba").get<std::array<float,4>>();
    return {rgba[0],rgba[1],rgba[2],rgba[3]};
}
inline vsg::vec4 reflectance(const EarthSurfaceSnapshot& s,const Entity& entry,
                     uint32_t triangle,const vsg::dvec3& hit,vsg::vec3& emission) {
    vsg::vec4 color=entry.tint;
    if(s.imagery_width && s.imagery_height && !s.imagery_rgba.empty() && s.imagery_uv.size()==s.vertices().size()) {
        const auto a=s.indices()[3*triangle], b=s.indices()[3*triangle+1], c=s.indices()[3*triangle+2];
        const auto e1=s.vertices()[b]-s.vertices()[a],e2=s.vertices()[c]-s.vertices()[a],p=simcore::toBody(hit)-s.vertices()[a];
        const double d00=glm::dot(e1,e1),d01=glm::dot(e1,e2),d11=glm::dot(e2,e2);
        const double denominator=d00*d11-d01*d01;
        if(denominator>1.e-20) {
            const double d20=glm::dot(p,e1),d21=glm::dot(p,e2);
            const auto u=float((d11*d20-d01*d21)/denominator);
            const auto v=float((d00*d21-d01*d20)/denominator);
            const auto uv=s.imagery_uv[a]*(1.f-u-v)+s.imagery_uv[b]*u+s.imagery_uv[c]*v;
            const auto x=std::clamp(int(uv.x*float(s.imagery_width)),0,int(s.imagery_width)-1);
            const auto y=std::clamp(int(uv.y*float(s.imagery_height)),0,int(s.imagery_height)-1);
            const auto at=4*(size_t(y)*s.imagery_width+x);
            const auto linear=[](uint8_t component) {
                const float c=component/255.f;
                return c<=.04045f?c/12.92f:std::pow((c+.055f)/1.055f,2.4f);
            };
            for(int channel=0;channel<3;++channel)color[channel]*=linear(s.imagery_rgba[at+channel]);
            color.a*=s.imagery_rgba[at+3]/255.f;
            if(!s.mr_rgba.empty()) {
                const float nonMetal=1.f-s.mr_rgba[at+2]/255.f;
                for(int channel=0;channel<3;++channel)color[channel]*=nonMetal;
                const auto finish=s.mr_rgba[at+3];
                if((finish==0&&color.a<.8f)||(finish>127&&finish<255))color.a=0.f;
            }
            if(!s.emissive_rgba.empty())emission=readEmission(s.emissive_rgba.data()+at,s.hdrEmission);
        }
    }
    if(entry.object->earth)for(int channel=0;channel<3;++channel)color[channel]*=.40f;
    return color;
}
inline Hit trace(const std::vector<Entity>& entities,const vsg::dvec3& start,const vsg::dvec3& ray,double limit) {
    Hit result;
    for(const auto& entry:entities) {
        if(!rayOverlaps(entry.worldBounds,start,ray,limit))continue;
        const auto origin=entry.inverse*start, localRay=direction(entry.inverse,ray);
        const auto& surface=entry.object->surface();
        double offset=0.;
        for(int depth=0;depth<5&&offset<limit;++depth) {
            glm::dvec3 point,n;
            uint32_t triangle=0;
            if(!surface.intersectLocal(simcore::toBody(origin+localRay*offset),simcore::toBody(localRay),limit-offset,point,n,&triangle))break;
            const auto hit=simcore::toScene(point),normal=simcore::toScene(n);
            const double distance=vsg::length(hit-origin);
            vsg::vec3 emission{};
            const auto color=reflectance(surface,entry,triangle,hit,emission);
            if(color.a<.45f) {offset=distance+.005;continue;}
            if(distance<limit) {
                result={&entry,entry.pose*hit,direction(entry.pose,normal),color,emission};
                limit=distance;
            }
            break;
        }
    }
    return result;
}

}
