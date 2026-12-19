#include <rocky_env/SensorAcceleration.h>
#include "SensorRayScene.h"
#include <algorithm>
#include <chrono>
#include <numeric>

namespace rockyenv::sensor {
static_assert(sizeof(glm::vec3)==3*sizeof(float), "BLAS vertices require packed xyz");
struct SensorAcceleration::MeshAcceleration {
    std::weak_ptr<const void> topology;
    std::vector<glm::vec3> vertices;
    std::vector<uint32_t> indices;
    std::vector<GpuBvhNode> nodes;
    std::vector<uint32_t> primitives;
    std::shared_ptr<const RayScene::Mesh> blas;

    void buildCompute() {
        const auto triangles=indices.size()/3;
        std::vector<uint32_t> order(triangles);
        std::iota(order.begin(),order.end(),0);
        primitives.reserve(triangles);
        const auto vertex=[&](uint32_t triangle,int corner){return vertices[indices[3*triangle+corner]];};
        const auto centroid=[&](uint32_t triangle){return (vertex(triangle,0)+vertex(triangle,1)+vertex(triangle,2))/3.f;};
        const auto subdivide=[&](const auto& self,size_t begin,size_t end)->uint32_t {
            const auto index=uint32_t(nodes.size());nodes.emplace_back();
            glm::vec3 lo(1e30f,1e30f,1e30f),hi(-1e30f,-1e30f,-1e30f);
            for(auto i=begin;i<end;++i)for(int corner=0;corner<3;++corner) {
                const auto p=vertex(order[i],corner);
                for(int axis=0;axis<3;++axis){lo[axis]=std::min(lo[axis],p[axis]);hi[axis]=std::max(hi[axis],p[axis]);}
            }
            nodes[index].lo=glm::vec4(lo,0);nodes[index].hi=glm::vec4(hi,0);
            if(end-begin<=8) {
                const auto first=uint32_t(primitives.size());
                primitives.insert(primitives.end(),order.begin()+begin,order.begin()+end);
                nodes[index].links=glm::uvec4(0,0,first,uint32_t(end-begin));
            } else {
                const auto extent=hi-lo;int axis=extent.y>extent.x?1:0;if(extent.z>extent[axis])axis=2;
                const auto middle=begin+(end-begin)/2;
                std::nth_element(order.begin()+begin,order.begin()+middle,order.begin()+end,
                    [&](uint32_t a,uint32_t b){return centroid(a)[axis]<centroid(b)[axis];});
                const auto left=self(self,begin,middle),right=self(self,middle,end);
                nodes[index].links=glm::uvec4(left,right,0,0);
            }
            return index;
        };
        subdivide(subdivide,0,triangles);
    }
};

SensorAcceleration::SensorAcceleration(SensorDevicePtr device, const std::vector<SceneInstance>& instances,
                                       Streams& upload, SceneResourceStats& stats_,
                                       const SensorAcceleration* previous)
    :owner_(device),instanceCount(instances.size()) {
    if(!device || instances.empty()) throw std::invalid_argument("empty sensor acceleration input");
    if(previous && previous->owner_->vk()!=device->vk()) previous=nullptr;
    const auto begin=std::chrono::steady_clock::now();
    stats_.accelerationBuilt=stats_.accelerationReused=0;
    stats_.accelerationTrianglesBuilt=0;
    upload={};
    auto& nodes=upload.nodes;
    auto& primitives=upload.primitives;
    auto& packed=upload.instances;
    std::vector<uint32_t> roots;
    const bool hardware=device->rayTracing();
    std::vector<RayScene::Input> rays;
    std::vector<std::pair<size_t,std::shared_ptr<MeshAcceleration>>> changed;
    stats_.accelerationSubmitMs=0;
    uint32_t triangleBase=0;
    for(const auto& instance:instances) {
        if(!instance.geometry) throw std::invalid_argument("missing instance geometry");
        const auto& mesh=*instance.geometry;
        if(mesh.indices.size()%3 || mesh.indices.size()>UINT32_MAX ||
           mesh.indices.size()/3>UINT32_MAX-triangleBase || mesh.positions.empty())
            throw std::invalid_argument("invalid sensor triangle range");
        const auto triangles=uint32_t(mesh.indices.size()/3);
        if(!triangles)throw std::invalid_argument("empty GPU instance geometry");
        const MeshKey key{instance.id,instance.geometryPart};
        std::shared_ptr<const MeshAcceleration> acceleration;
        std::shared_ptr<const MeshAcceleration> savedAcceleration;
        if(previous) {
            const auto saved=previous->meshAccelerations_.find(key);
            if(saved!=previous->meshAccelerations_.end()) {
                savedAcceleration=saved->second;
                if(instance.topology&&instance.topology==savedAcceleration->topology.lock())
                    acceleration=savedAcceleration;
            }
        }
        if(!acceleration) {
            if(savedAcceleration&&savedAcceleration->indices==mesh.indices&&savedAcceleration->vertices==mesh.positions) {
                acceleration=savedAcceleration;
            } else {
                for(auto i:mesh.indices)
                    if(i>=mesh.positions.size())throw std::invalid_argument("invalid sensor triangle index");
                auto built=std::make_shared<MeshAcceleration>();
                built->topology=instance.topology;
                built->indices=mesh.indices;
                built->vertices=mesh.positions;
                if(hardware)changed.emplace_back(rays.size(),built);
                else built->buildCompute();
                acceleration=std::move(built);
                ++stats_.accelerationBuilt;stats_.accelerationTrianglesBuilt+=triangles;
            }
        }
        if(acceleration==savedAcceleration)++stats_.accelerationReused;
        meshAccelerations_[key]=acceleration;
        if(hardware) {
            // The SBT's instance index is the current packed triangle offset.
            // A shared BLAS never carries indices from a prior revision's buffers.
            if(triangleBase>0xffffffu||triangles>0x1000000u-triangleBase)
                throw std::invalid_argument("TLAS triangle range exceeds 24-bit instance index");
            auto& input=rays.emplace_back();
            input.reuse=acceleration->blas;
            input.xyz=std::as_bytes(std::span(acceleration->vertices.data(),acceleration->vertices.size()));
            input.indices=acceleration->indices;
            input.instance.instanceCustomIndex=triangleBase;
            input.instance.mask=instance.visible?255:0;
            input.instance.flags=VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
            input.instance.transform=rayTransform(instance.transform);
        } else {
            const auto base=uint32_t(nodes.size()),leafBase=uint32_t(primitives.size());
            roots.push_back(base);
            for(auto node:acceleration->nodes) {
                if(node.links.w)node.links.z+=leafBase;
                else {node.links.x+=base;node.links.y+=base;}
                nodes.push_back(node);
            }
            for(const auto primitive:acceleration->primitives)primitives.push_back(triangleBase+primitive);
        }
        triangleBase+=triangles;
    }
    if(hardware) {
        const auto start=std::chrono::steady_clock::now();
        tlas=buildRayScene(device,rays);
        for(auto& [index,mesh]:changed)mesh->blas=tlas->mesh(index);
        stats_.accelerationSubmitMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
    }
    else {
        // A small hierarchy of block roots keeps compute traversal at one
        // matrix pair per logical object, even for terrain split into 64 blocks.
        const auto join=[&](const auto& self,size_t first,size_t last)->uint32_t {
            if(last-first==1)return roots[first];
            glm::vec4 lo=nodes[roots[first]].lo,hi=nodes[roots[first]].hi;
            for(size_t i=first+1;i<last;++i)for(int axis=0;axis<3;++axis) {
                lo[axis]=std::min(lo[axis],nodes[roots[i]].lo[axis]);
                hi[axis]=std::max(hi[axis],nodes[roots[i]].hi[axis]);
            }
            const auto extent=hi-lo;int axis=extent.y>extent.x?1:0;if(extent.z>extent[axis])axis=2;
            const auto middle=first+(last-first)/2;
            std::nth_element(roots.begin()+first,roots.begin()+middle,roots.begin()+last,[&](uint32_t a,uint32_t b) {
                return nodes[a].lo[axis]+nodes[a].hi[axis]<nodes[b].lo[axis]+nodes[b].hi[axis];
            });
            const auto left=self(self,first,middle),right=self(self,middle,last);
            nodes.push_back({lo,hi,{left,right,0,0}});return uint32_t(nodes.size()-1);
        };
        for(size_t first=0;first<instances.size();) {
            const auto& owner=instances[first];size_t end=first+1;
            if(owner.geometryPart)while(end<instances.size()&&instances[end].geometryPart&&instances[end].id==owner.id) {
                if(instances[end].transform!=owner.transform||instances[end].visible!=owner.visible)
                    throw std::invalid_argument("GPU geometry parts must share one object pose and mask");
                ++end;
            }
            packed.push_back({glm::mat4(owner.transform),glm::mat4(glm::inverse(owner.transform)),
                              {join(join,first,end),owner.visible?1u:0u,0,0}});
            computeInstanceSpans_.emplace_back(first,end);first=end;
        }
    }
    stats_.accelerationHostMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count()-stats_.accelerationSubmitMs;
}
void SensorAcceleration::setTransforms(const std::vector<glm::dmat4>& transforms,const std::vector<bool>& visible,
                                       std::vector<GpuSceneInstance>& instances) {
    if(transforms.size()!=instanceCount||visible.size()!=instanceCount)throw std::invalid_argument("GPU instance topology mismatch");
    if(!instanceCount)return; // keep the internal empty-scene primitive masked
    if(tlas) {
        for(size_t i=0;i<instanceCount;++i)tlas->setPose(i,rayTransform(transforms[i]),visible[i]);
        return;
    }
    if(instances.size()!=computeInstanceSpans_.size())
        throw std::invalid_argument("sensor compute instance stream size mismatch");
    for(size_t i=0;i<computeInstanceSpans_.size();++i) {
        const auto [first,last]=computeInstanceSpans_[i];
        for(size_t part=first+1;part<last;++part)if(transforms[first]!=transforms[part]||visible[first]!=visible[part])
            throw std::invalid_argument("GPU geometry parts must retain one object pose and mask");
        instances[i].objectToWorld=glm::mat4(transforms[first]);instances[i].worldToObject=glm::mat4(glm::inverse(transforms[first]));
        instances[i].meta.y=visible[first]?1u:0u;
    }
}

}
