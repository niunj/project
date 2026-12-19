#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vsgraysim/earth/LocalLightingSurfaceBinding.h>
#include <vsgraysim/earth/TerrainCloudShadow.h>
#include <vsgraysim/earth/VoxelOcean.h>
#include <cstdlib>
#include <vsgraysim/earth/EarthSurface.h>
#include <rocky_env/AtmosphereRender.h>
#include "EarthShader.h"
#include "VsgGraphicsPipelineBinding.h"
#include <vsg/utils/GraphicsPipelineConfigurator.h>
#include <vsg/state/ViewDependentState.h>
#include <vsg/state/BindDescriptorSet.h>
#include <vsg/state/DescriptorImage.h>
#include <vsg/state/DescriptorBuffer.h>
#include <cstring>
#include <cmath>
#include <limits>
namespace vsgraysim::earth {
namespace {
vsg::ref_ptr<vsg::ubvec4Array2D> materialDetailImage() {
    static const auto tile=[] {
        constexpr unsigned size=64;
        auto image=vsg::ubvec4Array2D::create(size,size);
        image->properties.format=VK_FORMAT_R8G8B8A8_UNORM;
        const auto value=[](uint32_t x,uint32_t y,uint32_t channel){
            uint32_t hash=x*1597334677u^y*3812015801u^(1+channel)*2798796415u;
            hash=(hash^(hash>>16))*2246822519u;
            return float((hash^(hash>>13))>>24);
        };
        for(unsigned y=0;y<size;++y)for(unsigned x=0;x<size;++x){
            auto& sample=(*image)(x,y);
            const unsigned wavelengths[]={2,8,4};
            for(unsigned channel=0;channel<3;++channel){
                const unsigned period=wavelengths[channel],count=size/period;
                const unsigned u=x/period,v=y/period;
                const float sx=float(x%period)/period,sy=float(y%period)/period;
                const float fx=sx*sx*(3-2*sx),fy=sy*sy*(3-2*sy);
                const auto blend=[](float a,float b,float f){return a+(b-a)*f;};
                sample[channel]=uint8_t(std::lround(blend(
                    blend(value(u,v,channel),value((u+1)%count,v,channel),fx),
                    blend(value(u,(v+1)%count,channel),value((u+1)%count,(v+1)%count,channel),fx),fy)));
            }
            sample.a=255;
        }
        return image;
    }();
    return tile;
}
}
TerrainCloudShadow::TerrainCloudShadow(const EarthSurfaceSnapshot& surface,vsg::ref_ptr<vsg::VertexIndexDraw> draw,
                                     std::shared_ptr<rockyenv::CloudGpuResources> cloud,
                                     const EarthSurfaceSnapshot* pinnedTexture,bool localTerrain,bool pagedTexture) {
    if(!cloud)cloud=rockyenv::createCloudGpuResources();
    auto shaders=vsg::ShaderSet::create(vsg::ShaderStages{
        earthShader("terrain_cloud_shadow.vert"),earthShader("terrain_cloud_shadow.frag")});
    shaders->addAttributeBinding("position","",0,VK_FORMAT_R32G32B32_SFLOAT,{});
    shaders->addAttributeBinding("normal","",1,VK_FORMAT_R32G32B32_SFLOAT,{});
    shaders->addAttributeBinding("texcoord","",2,VK_FORMAT_R32G32_SFLOAT,{});
    shaders->addPushConstantRange("camera","",VK_SHADER_STAGE_VERTEX_BIT,0,128);
    shaders->addDescriptorBinding("shadow","",0,0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,
                                  VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("albedo","",0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("cloud","",0,2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("cloudDetail","",0,3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("sparseCloudPages","",0,4,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("sparseCloudAtlas","",0,5,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("sparseCloud","",0,6,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("gpuCloudState","",0,7,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("gpuCloud","",0,8,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("pinnedAlbedo","",0,9,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("airTransmission","",0,10,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("materialDetail","",0,11,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("skyLighting","",0,12,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("skyLightingState","",0,13,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("surfaceCloudShadow","",0,20,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("surfaceCloudShadowState","",0,21,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    declareLocalLightingSurface(*shaders);
    shaders->addDescriptorBinding("albedoRegion","",0,19,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("geometryLights","",1,0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("geometryDepth","",1,2,VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->addDescriptorBinding("geometryNearest","",1,3,VK_DESCRIPTOR_TYPE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shaders->customDescriptorSetBindings.push_back(vsg::ViewDependentStateBinding::create(1));
    auto cfg=vsg::GraphicsPipelineConfigurator::create(shaders);
    cfg->enableArray("position",VK_VERTEX_INPUT_RATE_VERTEX,sizeof(vsg::vec3));
    cfg->enableArray("normal",VK_VERTEX_INPUT_RATE_VERTEX,sizeof(vsg::vec3));
    cfg->enableArray("texcoord",VK_VERTEX_INPUT_RATE_VERTEX,sizeof(vsg::vec2));
    parameters_=vsg::vec4Array::create(15,vsg::vec4{});
    (*parameters_)[14].x=localTerrain&&!std::getenv("VSGRAYSIM_REFERENCE_TERRAIN_LIGHTING")?1.f:0.f;
    (*parameters_)[14].y=localTerrain&&std::getenv("VSGRAYSIM_TERRAIN_SHADOW_DEBUG")?1.f:0.f;
    (*parameters_)[14].z=localTerrain&&
        !std::getenv("VSGRAYSIM_REFERENCE_TERRAIN_LAYERS")?1.f:0.f;
    (*parameters_)[14].w=std::getenv("VSGRAYSIM_REFERENCE_DIRECT_SHADOWS")?0.f:1.f;
    (*parameters_)[11].w=pinnedTexture?1.f:0.f;
    if(pinnedTexture) {
        const double spanX=surface.max_x-surface.min_x,spanZ=surface.max_z-surface.min_z;
        (*parameters_)[12]=vsg::vec4(
            float((pinnedTexture->min_x-surface.min_x)/spanX),
            float((pinnedTexture->min_z-surface.min_z)/spanZ),
            float((pinnedTexture->max_x-pinnedTexture->min_x)/spanX),
            float((pinnedTexture->max_z-pinnedTexture->min_z)/spanZ));
    }
    auto imageFor=[](const EarthSurfaceSnapshot& source,bool coarse) {
        const bool textured=!source.imagery_rgba.empty();
        const unsigned limit=coarse?256u:std::numeric_limits<unsigned>::max();
        const unsigned width=textured?std::min(limit,source.imagery_width):1;
        const unsigned height=textured?std::min(limit,source.imagery_height):1;
        auto image=vsg::ubvec4Array2D::create(width,height);
        image->properties.format=VK_FORMAT_R8G8B8A8_SRGB;
        if(textured) {
            if(source.imagery_rgba.size()!=4ULL*source.imagery_width*source.imagery_height)
                throw std::invalid_argument("invalid terrain imagery dimensions");
            if(width==source.imagery_width&&height==source.imagery_height)
                std::memcpy(image->dataPointer(),source.imagery_rgba.data(),source.imagery_rgba.size());
            else for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){
                const auto sourceX=(2*x+1)*source.imagery_width/(2*width);
                const auto sourceY=(2*y+1)*source.imagery_height/(2*height);
                const auto* pixel=source.imagery_rgba.data()+4*(size_t(sourceY)*source.imagery_width+sourceX);
                (*image)(x,y)=vsg::ubvec4(pixel[0],pixel[1],pixel[2],pixel[3]);
            }
        } else {
            (*image)[0]=vsg::ubvec4(194,185,163,255);
        }
        return image;
    };
    auto albedo=imageFor(surface,pagedTexture);
    if(pagedTexture)fallbackTextureBytes_=albedo->dataSize();
    auto imageSampler=vsg::Sampler::create();
    imageSampler->addressModeU=imageSampler->addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    imageSampler->maxLod=VK_LOD_CLAMP_NONE;
    cfg->assignTexture("albedo",albedo,imageSampler);
    cfg->assignTexture("pinnedAlbedo",pinnedTexture?imageFor(*pinnedTexture,false):albedo,imageSampler);
    cfg->assignDescriptor("albedoRegion",vsg::vec4Value::create(vsg::vec4(1,1,0,0)));
    auto frame=simcore::geo::makeEnuToWorldMatrix(surface.anchor);
    for(int i=0;i<4;++i) (*parameters_)[i+4]=vsg::vec4(frame[i]);
    parameters_->properties.dataVariance=vsg::DYNAMIC_DATA;
    cfg->assignDescriptor("shadow",parameters_);
    auto sampler=vsg::Sampler::create();
    sampler->addressModeU=VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler->addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler->addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler->maxLod=VK_LOD_CLAMP_NONE;
    cfg->assignTexture("cloud",planetCloudTexture(),sampler);
    auto detailSampler=vsg::Sampler::create();
    detailSampler->addressModeU=detailSampler->addressModeV=detailSampler->addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    detailSampler->maxLod=VK_LOD_CLAMP_NONE;
    cfg->assignTexture("cloudDetail",planetCloudDetailTexture(),detailSampler);
    auto sparseSampler=vsg::Sampler::create();
    sparseSampler->addressModeU=sparseSampler->addressModeV=sparseSampler->addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sparseSampler->maxLod=0;
    cfg->assignTexture("sparseCloudPages",planetSparseCloudPageTable(),planetSparseCloudPageSampler());
    cfg->assignTexture("sparseCloudAtlas",planetSparseCloudAtlas(),sparseSampler);
    cfg->assignDescriptor("sparseCloud",planetSparseCloudParameters());
    cfg->assignTexture("gpuCloudState",vsg::ImageInfoList{cloud->image});
    cfg->assignDescriptor("gpuCloud",cloud->layout);
    auto airSampler=vsg::Sampler::create();
    airSampler->addressModeU=airSampler->addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    airSampler->maxLod=0.f;
    cfg->assignTexture("airTransmission",rockyenv::referenceAtmosphereTransmittance(),airSampler);
    auto materialSampler=vsg::Sampler::create();
    materialSampler->addressModeU=materialSampler->addressModeV=VK_SAMPLER_ADDRESS_MODE_REPEAT;
    materialSampler->maxLod=VK_LOD_CLAMP_NONE;
    cfg->assignTexture("materialDetail",materialDetailImage(),materialSampler);
    cfg->assignTexture("skyLighting",vsg::ImageInfoList{cloud->skyLighting});
    cfg->assignDescriptor("skyLightingState",cloud->reflectionState);
    cfg->assignTexture("surfaceCloudShadow",vsg::ImageInfoList{cloud->surfaceCloudShadow});
    cfg->assignDescriptor("surfaceCloudShadowState",cloud->surfaceCloudShadowState);
    assignLocalLightingSurface(*cfg,*cloud);
    shaders->variants.emplace(cfg->shaderHints,shaders->stages);
    cfg->init();
    node=vsg::StateGroup::create();cfg->copyTo(node);bindLocalLightingSurface(*node,*cloud);
    render::bindNativeVoxelGraphics(*node);
    node->addChild(draw);
}
TerrainCloudShadow::TerrainCloudShadow(const TerrainCloudShadow& previous,vsg::ref_ptr<vsg::VertexIndexDraw> geometry)
    :node(vsg::StateGroup::create(*previous.node)),parameters_(previous.parameters_),
    fallbackTextureBytes_(previous.fallbackTextureBytes_) {
    node->children.clear();
    node->addChild(geometry);
}
vsg::ref_ptr<vsg::ImageInfo> TerrainCloudShadow::baseColorImage() const {
    for(const auto& command:node->stateCommands) {
        const auto bind=command.cast<vsg::BindDescriptorSet>();
        if(!bind||bind->firstSet!=0)continue;
        for(const auto& descriptor:bind->descriptorSet->descriptors)
            if(descriptor->dstBinding==1) {
                const auto source=descriptor.cast<vsg::DescriptorImage>();
                return source->imageInfoList.front();
            }
    }
    throw std::runtime_error("terrain page is missing its albedo descriptor");
}
vsg::ref_ptr<vsg::ImageInfo> TerrainCloudShadow::texturePageImage(vsg::ref_ptr<vsg::Data> data) const {
    return vsg::ImageInfo::create(baseColorImage()->sampler,data);
}
vsg::ref_ptr<vsg::StateGroup> TerrainCloudShadow::texturePage(vsg::ref_ptr<vsg::ImageInfo> image,
    const vsg::vec4& remap,vsg::ref_ptr<vsg::VertexIndexDraw> geometry) const {
    for(const auto& command:node->stateCommands){
        const auto bind=command.cast<vsg::BindDescriptorSet>();
        if(!bind||bind->firstSet!=0)continue;
        auto descriptors=bind->descriptorSet->descriptors;
        for(auto& descriptor:descriptors){
            if(descriptor->dstBinding==1){
                descriptor=vsg::DescriptorImage::create(image,1,0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
            }else if(descriptor->dstBinding==19){
                descriptor=vsg::DescriptorBuffer::create(vsg::vec4Value::create(remap),19,0,
                    VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
            }
        }
        auto page=vsg::StateGroup::create();
        page->add(vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_GRAPHICS,bind->layout,0,descriptors));
        page->addChild(geometry);
        return page;
    }
    throw std::runtime_error("terrain page is missing its source descriptor set");
}
void TerrainCloudShadow::update(const PlanetWeatherFrame& weather,const vsg::vec3& horizon,const vsg::vec3& zenith,bool atmosphere,const VoxelOcean* ocean) {
    (*parameters_)[0]=planetAdvection(weather);
    (*parameters_)[1]=vsg::vec4(weather.sun,weather.overcastAmount>=0?weather.overcastAmount:(weather.overcast?1.f:0.f));
    (*parameters_)[2]=vsg::vec4(weather.moon,weather.moonPhase);
    (*parameters_)[3]=vsg::vec4(weather.clouds?weather.cover:0,weather.opticalDepth,weather.cloudBase,weather.cloudHeight);
    (*parameters_)[8]=vsg::vec4(vsg::vec3(weather.eye),atmosphere?1.f:0.f);
    (*parameters_)[9]=vsg::vec4(weather.overcastAmount>=0?weather.fogLight:horizon,weather.turbidity);
    (*parameters_)[10]=vsg::vec4(weather.exposure,weather.wetness,weather.snowCover,weather.overcastAmount>=0?1.f:0.f);
    auto& context=(*parameters_)[11];
    context.x=zenith.x;context.y=zenith.y;context.z=zenith.z;
    (*parameters_)[13]=ocean&&!std::getenv("VSGRAYSIM_OCEAN_LEGACY_EFFECTS")?vsg::vec4(float(ocean->fogVisibility),float(ocean->fogHeight),float(weather.seaLevel),1.f):(weather.fogVisibility>0?vsg::vec4(weather.fogVisibility,weather.fogHeight,weather.seaLevel,2.f):vsg::vec4{});
    if(weather.overcastAmount>=0&&weather.fogVisibility>0)(*parameters_)[13]=vsg::vec4(weather.fogVisibility,weather.fogHeight,weather.seaLevel,2.f);
    parameters_->dirty();
}
}
