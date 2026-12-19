#include "AircraftExterior.h"
#include <vsgraysim/core/DisplayAsset.h>
#include <vsg/all.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <vsgraysim/core/ObjLoader.h>

namespace vsgraysim::viewport3d {
namespace {
vsg::ref_ptr<vsg::Node> texturedObj(const std::string& path,vsg::ref_ptr<vsg::Options> options){
    std::vector<vsgraysim::ObjMaterialSlot> slots;auto source=vsgraysim::loadObjNode(path,options,&slots);auto group=source.cast<vsg::Group>();if(!group)return source;
    auto result=vsg::Group::create();auto builder=vsg::Builder::create();builder->options=options;
    for(size_t index=0;index<group->children.size();++index){auto material=group->children[index].cast<vsg::StateGroup>();if(!material){result->addChild(group->children[index]);continue;}
        const auto slot=index<slots.size()?slots[index]:vsgraysim::ObjMaterialSlot{};vsg::StateInfo state;state.lighting=true;
        if(!slot.map_kd.empty())state.image=readDisplayTexture((std::filesystem::path(path).parent_path()/slot.map_kd).string());
        if(state.image&&state.image->properties.format==VK_FORMAT_R8G8B8A8_UNORM)state.image->properties.format=VK_FORMAT_R8G8B8A8_SRGB;
        auto surface=builder->createStateGroup(state);
        for(const auto& child:material->children){auto old=child.cast<vsg::VertexIndexDraw>();if(!old||old->arrays.size()<2||!old->indices||!old->arrays[0]->data||!old->arrays[1]->data){surface->addChild(child);continue;}
            auto vertices=old->arrays[0]->data,normals=old->arrays[1]->data;auto uv=vsg::vec2Array::create(vertices->valueCount());
            if(old->arrays.size()>2)if(auto sourceUV=old->arrays[2]->data.cast<vsg::vec2Array>()){for(size_t i=0;i<std::min(uv->size(),sourceUV->size());++i){(*uv)[i]=(*sourceUV)[i];if(state.image&&state.image->properties.origin==vsg::TOP_LEFT)(*uv)[i].y=1-(*uv)[i].y;}}
            auto color=vsg::vec4Array::create({slot.diffuse});auto draw=vsg::VertexIndexDraw::create();draw->assignArrays({vertices,normals,uv,color});draw->assignIndices(old->indices->data);draw->indexCount=old->indexCount;draw->instanceCount=1;surface->addChild(draw);
        }result->addChild(surface);
    }return result;
}
}
vsg::ref_ptr<vsg::Node> loadAircraftExterior(const std::string& path,const std::string& upAxis,
        const std::string&,double maximumDimension,vsg::ref_ptr<vsg::Options> options,bool& missingAsset,double headingDegrees){
    vsg::ref_ptr<vsg::Node> model;if(!path.empty())try{model=std::filesystem::path(path).extension()==".obj"?texturedObj(path,options):readDisplayAsset(path,options);}catch(const vsg::Exception&){}catch(const std::exception&){}
    missingAsset=!model;
    if(missingAsset)return {};
    auto oriented=vsg::MatrixTransform::create();oriented->matrix=vsg::rotate(vsg::radians(headingDegrees),vsg::dvec3(0,1,0))*(upAxis=="z"?vsg::rotate(vsg::radians(-90.),vsg::dvec3(1,0,0)):vsg::dmat4(1));oriented->addChild(model);
    vsg::ComputeBounds bounds;oriented->accept(bounds);
    if(!bounds.bounds.valid())return oriented;
    const auto size=bounds.bounds.max-bounds.bounds.min;const auto centre=(bounds.bounds.min+bounds.bounds.max)*.5;
    const double span=std::max({size.x,size.y,size.z});const double scale=span>1e-9?maximumDimension/span:1.;
    auto normalized=vsg::MatrixTransform::create();normalized->matrix=vsg::scale(scale,scale,scale)*vsg::translate(-centre);normalized->addChild(oriented);return normalized;
}
}
