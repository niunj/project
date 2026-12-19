#include "CloudSurfaceShadow.h"
#include "NativeComputeGrid.h"
#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vsg/all.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace rockyenv {
namespace {
constexpr uint32_t side=128;
constexpr double diameter=32000.;
constexpr auto shaderStages=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;

vsg::ref_ptr<vsg::PipelineBarrier> imageBarrier(const vsg::ref_ptr<vsg::Image>& image,bool beforeWrite) {
    const VkAccessFlags source=beforeWrite?VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT:VK_ACCESS_SHADER_WRITE_BIT;
    const VkAccessFlags destination=beforeWrite?VK_ACCESS_SHADER_WRITE_BIT:VK_ACCESS_SHADER_READ_BIT;
    auto barrier=vsg::ImageMemoryBarrier::create(source,destination,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,
        VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,image,
        VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1});
    return vsg::PipelineBarrier::create(beforeWrite?shaderStages:VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                     beforeWrite?VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT:shaderStages,0,barrier);
}
}

void prepareCloudSurfaceShadow(vsg::Device& device,CloudGpuResources& resources) {
    if(resources.surfaceCloudShadow->imageLayout==VK_IMAGE_LAYOUT_GENERAL||
       std::getenv("VSGRAYSIM_REFERENCE_SURFACE_CLOUD_SHADOW"))return;
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(*device.getPhysicalDevice(),VK_FORMAT_R16G16B16A16_SFLOAT,&format);
    constexpr auto required=VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if((format.optimalTilingFeatures&required)!=required)return;
    auto clear=vsg::usvec4Array2D::create(side,side,vsg::usvec4(0x3c00,0x3c00,0,0));
    clear->properties.format=VK_FORMAT_R16G16B16A16_SFLOAT;
    auto image=vsg::Image::create(clear);
    image->usage|=VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    resources.surfaceCloudShadow->imageView=vsg::ImageView::create(image);
    resources.surfaceCloudShadow->imageLayout=VK_IMAGE_LAYOUT_GENERAL;
}

CloudSurfaceShadow::CloudSurfaceShadow(vsg::Device* device,const std::shared_ptr<CloudGpuResources>& cloud)
    :commands(vsg::Switch::create()),state_(cloud->surfaceCloudShadowState) {
    if(!device||cloud->surfaceCloudShadow->imageLayout!=VK_IMAGE_LAYOUT_GENERAL)return;
    auto compute=NativeComputeGrid::create();
    compute->shaders={"surface_cloud_shadow.comp"};
    // Reuse the canonical cloud density textures and chart schema.
    const auto source=createCloudSceneBinding(cloud,vsg::dmat4());
    const auto& density=source->descriptors->descriptors;
    const auto& field=cloud->surfaceCloudShadow;
    auto output=vsg::ImageInfo::create(vsg::ref_ptr<vsg::Sampler>{},field->imageView,VK_IMAGE_LAYOUT_GENERAL);
    vsg::Descriptors bindings{density.begin()+1,density.end()};
    bindings.push_back(vsg::DescriptorBuffer::create(state_,9));
    bindings.push_back(vsg::DescriptorImage::create(output,10,0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE));
    compute->resources.push_back(std::move(bindings));
    auto work=vsg::Commands::create();
    work->addChild(imageBarrier(field->imageView->image,true));
    work->addChild(NativeGridStep::create(compute,0,0,VkExtent3D{side/8,side/8,1}));
    work->addChild(imageBarrier(field->imageView->image,false));
    commands->addChild(false,work);
    available_=true;
}

void CloudSurfaceShadow::update(const VoxelWeatherFrame& frame) {
    commands->setAllChildren(false);
    const bool eligible=available_&&frame.clouds&&frame.cover>0.f&&frame.cloudHeight>frame.cloudBase&&
        std::abs(frame.precipitationAltitude)<18000.f&&vsg::length(frame.eye)>6.e6;
    if(!eligible) {
        if(valid_){(*state_)[3].w=0.f;state_->dirty();}
        valid_=false;
        return;
    }
    const auto geo=simcore::geo::ecefToGeodetic(frame.eye.x,frame.eye.y,frame.eye.z);
    const auto observer=simcore::geo::geodeticToECEF(geo.x,geo.y,0.);
    const bool recenter=!valid_||vsg::length(observer-centre_)>diameter*.24;
    const double elapsed=std::abs(frame.seconds-previous_.seconds);
    const bool refresh=recenter||elapsed>=std::clamp(12./std::max(1.f,frame.windSpeed),.25,.65)||
        frame.seconds<previous_.seconds||frame.cloudAnchor!=previous_.cloudAnchor||
        frame.cloudObjects!=previous_.cloudObjects||frame.denseRegionalClouds!=previous_.denseRegionalClouds||
        frame.overcast!=previous_.overcast||std::abs(frame.overcastAmount-previous_.overcastAmount)>.01f||
        std::abs(frame.cover-previous_.cover)>.008f||std::abs(frame.opticalDepth-previous_.opticalDepth)>.10f||
        std::abs(frame.cloudBase-previous_.cloudBase)>4.f||std::abs(frame.cloudHeight-previous_.cloudHeight)>4.f||
        vsg::length(frame.sun-previous_.sun)>.0012f||vsg::length(frame.moon-previous_.moon)>.0012f||
        std::abs(frame.moonPhase-previous_.moonPhase)>.003f||
        vsg::length(frame.windAxis-previous_.windAxis)>.012||std::abs(frame.windSpeed-previous_.windSpeed)>.25f;
    if(!refresh)return;
    if(recenter)centre_=observer;
    const auto centreGeo=simcore::geo::ecefToGeodetic(centre_.x,centre_.y,centre_.z);
    const auto up=simcore::geo::geoUp(centreGeo.x,centreGeo.y);
    const auto east=simcore::geo::geoEast(centreGeo.x,centreGeo.y);
    const auto north=vsg::cross(up,east);
    const auto sun=vsg::dvec3(frame.sun),moon=vsg::dvec3(frame.moon);
    const auto sunElevation=vsg::dot(up,sun),moonElevation=vsg::dot(up,moon);
    (*state_)[0]=vsg::vec4(vsg::vec3(centre_),float(1./diameter));
    (*state_)[1]=vsg::vec4(vsg::vec3(east),float(diameter/side));
    (*state_)[2]=vsg::vec4(vsg::vec3(north),frame.cloudBase);
    (*state_)[3]=vsg::vec4(vsg::vec3(up),1.f);
    (*state_)[4]=vsg::vec4(frame.sun,sunElevation>.10?1.f:0.f);
    (*state_)[5]=vsg::vec4(frame.moon,moonElevation>.10&&frame.moonPhase>.015&&sunElevation<.10?1.f:0.f);
    state_->dirty();
    commands->setAllChildren(true);
    previous_=frame;
    valid_=true;
}

}
