#include <vsgraysim/earth/OrbitalGlobe.h>
#include "EarthShader.h"
#include "VsgGraphicsPipelineBinding.h"
#include "VsgVoxelDraw.h"
#include <vsgraysim/earth/OrbitalGeometry.h>
#include <stdexcept>
#include <vsg/core/Array2D.h>
#include <vsg/io/Options.h>
#include <vsg/nodes/VertexIndexDraw.h>
#include <vsg/state/ShaderStage.h>
#include <vsg/utils/GraphicsPipelineConfigurator.h>
#include <cmath>
#include <cstring>
#include <numeric>

namespace vsgraysim::earth {
OrbitalGlobe::OrbitalGlobe(std::shared_ptr<const OrbitalSurface> data,
                         std::shared_ptr<rockyenv::CloudGpuResources> cloud) : source(std::move(data)) {
    if(!cloud)cloud=rockyenv::createCloudGpuResources();
    if (!source || !source->side || source->side>256 || !source->texture_side || source->texture_side>256 ||
        source->heights.size()!=2ULL*source->side*source->side ||
        source->rgba.size()!=8ULL*source->texture_side*source->texture_side)
        throw std::invalid_argument("invalid orbital voxel grid or imagery dimensions");
    const unsigned t=source->texture_side;
    const OrbitalGeometry geometry(*source,true);
    const auto& elements=geometry.elements;
    auto positions=vsg::vec3Array::create(geometry.vertices.size());
    auto uv=vsg::vec2Array::create(geometry.coords.size());
    auto normalArray=vsg::vec3Array::create(geometry.normals.size());
    for(size_t i=0;i<geometry.vertices.size();++i) {
        const auto& v=geometry.vertices[i];
        const auto& n=geometry.normals[i];
        const auto& st=geometry.coords[i];
        (*positions)[i].set(v.x,v.y,v.z);
        (*normalArray)[i].set(n.x,n.y,n.z);
        (*uv)[i].set(st.x,st.y);
    }
    auto texture=vsg::ubvec4Array2D::create(2*t,t);
    std::memcpy(texture->dataPointer(),source->rgba.data(),source->rgba.size());
    texture->properties.format=VK_FORMAT_R8G8B8A8_SRGB;
    auto shaders=vsg::ShaderSet::create(vsg::ShaderStages{
        earthShader("voxel_globe.vert"), earthShader("voxel_globe.frag")});
    shaders->addAttributeBinding("position","",0,VK_FORMAT_R32G32B32_SFLOAT,{});
    shaders->addAttributeBinding("uv","",1,VK_FORMAT_R32G32_SFLOAT,{});
    shaders->addAttributeBinding("normal","",2,VK_FORMAT_R32G32B32_SFLOAT,{});
    shaders->addDescriptorBinding("imagery","",0,0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("windows","",0,1,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addPushConstantRange("camera","",VK_SHADER_STAGE_VERTEX_BIT,0,128);
    shaders->addDescriptorBinding("cloudMap","",0,2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("cloudDetail","",0,3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("sparseCloudPages","",0,4,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("sparseCloudAtlas","",0,5,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("sparseCloud","",0,6,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("gpuCloudState","",0,7,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("gpuCloud","",0,8,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    auto pipeline=vsg::GraphicsPipelineConfigurator::create(shaders);
    vsg::DataList arrays;
    pipeline->assignArray(arrays,"position",VK_VERTEX_INPUT_RATE_VERTEX,positions);
    pipeline->assignArray(arrays,"uv",VK_VERTEX_INPUT_RATE_VERTEX,uv);
    pipeline->assignArray(arrays,"normal",VK_VERTEX_INPUT_RATE_VERTEX,normalArray);
    auto sampler=vsg::Sampler::create();
    sampler->addressModeU=VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler->addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler->addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler->maxLod=VK_LOD_CLAMP_NONE;
    pipeline->assignTexture("imagery",texture,sampler);
    pipeline->assignTexture("cloudMap",planetCloudTexture(),sampler);
    auto detailSampler=vsg::Sampler::create();
    detailSampler->addressModeU=detailSampler->addressModeV=detailSampler->addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    detailSampler->maxLod=VK_LOD_CLAMP_NONE;
    pipeline->assignTexture("cloudDetail",planetCloudDetailTexture(),detailSampler);
    auto sparseSampler=vsg::Sampler::create();
    sparseSampler->addressModeU=sparseSampler->addressModeV=sparseSampler->addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sparseSampler->maxLod=0;
    pipeline->assignTexture("sparseCloudPages",planetSparseCloudPageTable(),planetSparseCloudPageSampler());
    pipeline->assignTexture("sparseCloudAtlas",planetSparseCloudAtlas(),sparseSampler);
    pipeline->assignDescriptor("sparseCloud",planetSparseCloudParameters());
    pipeline->assignTexture("gpuCloudState",vsg::ImageInfoList{cloud->image});
    pipeline->assignDescriptor("gpuCloud",cloud->layout);
    windows_=vsg::vec4Array::create(7,vsg::vec4{});
    (*windows_)[4]=vsg::vec4(1,1,0,0);
    (*windows_)[2]=vsg::vec4{};
    windows_->properties.dataVariance=vsg::DYNAMIC_DATA;
    pipeline->assignDescriptor("windows",windows_);
    // The orbital shaders have one fixed interface and are already compiled.
    shaders->variants.emplace(pipeline->shaderHints, shaders->stages);
    pipeline->init();
    node=vsg::StateGroup::create();
    pipeline->copyTo(node);
    render::bindNativeVoxelGraphics(*node);
    auto draw=render::VsgVoxelIndexedDraw::create();
    draw->assignArrays(arrays);
    auto indices=vsg::uintArray::create(elements.size());
    std::copy(elements.begin(),elements.end(),indices->begin());
    draw->assignIndices(indices);
    draw->indexCount=elements.size();
    draw->instanceCount=1;
    node->addChild(draw);
}

void OrbitalGlobe::setWeather(const PlanetWeatherFrame& f) {
    (*windows_)[5]=planetAdvection(f);
    (*windows_)[6]=vsg::vec4(f.clouds?f.cover:0.f,f.opticalDepth,f.cloudBase,f.cloudHeight);
    windows_->dirty();
}
void OrbitalGlobe::setLighting(const vsg::vec3& moon,float phase,float exposure,float turbidity) {
    (*windows_)[3]=vsg::vec4(moon,phase);
    (*windows_)[4]=vsg::vec4(exposure,turbidity,0,0);
    windows_->dirty();
}
void OrbitalGlobe::setSun(const vsg::vec3& direction) {
    auto value=vsg::vec4(direction,1.f);
    if(value!=(*windows_)[2]) { (*windows_)[2]=value;windows_->dirty(); }
}
bool OrbitalGlobe::intersect(const vsg::dvec3& origin,const vsg::dvec3& direction,vsg::dvec3& hit) const {
    if(!query_)query_=std::make_shared<OrbitalGeometry>(*source);
    std::array<glm::vec4,2> bounds{};
    for(unsigned i=0;i<bounds.size();++i) {
        const auto& w=(*windows_)[i];
        bounds[i]=glm::vec4(w.x,w.y,w.z,w.w);
    }
    glm::dvec3 point;
    if(!query_->intersect({origin.x,origin.y,origin.z},{direction.x,direction.y,direction.z},bounds,point))return false;
    hit.set(point.x,point.y,point.z);
    return true;
}
void OrbitalGlobe::setWindows(const TileKey& active, std::optional<TileKey> observer) {
    const auto footprint=[](const TileKey& key) {
        const auto v=OrbitalGeometry::footprint(key);
        return vsg::vec4(v.x,v.y,v.z,v.w);
    };
    (*windows_)[0]=footprint(active);
    (*windows_)[1]=observer?footprint(*observer):vsg::vec4{};
    windows_->dirty();
}
}
