#include "WeatherReflection.h"
#include "EarthShaderArchive.h"
#include "AtmosphereLUT.h"
#include "CloudSurfaceShadow.h"
#include "VulkanComputeDispatch.h"
#include "VsgRenderScope.h"
#include <cmath>
#include <cstdlib>
#include <vsg/all.h>
namespace rockyenv {
vsg::ref_ptr<vsg::ColorBlendState> weatherLayerBlend(bool premultiplied) {
    auto blend = vsg::ColorBlendState::create();
    blend->configureAttachments(true);
    auto &a = blend->attachments[0];
    a.srcColorBlendFactor = premultiplied ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_SRC_ALPHA;
    a.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    a.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    return blend;
}
vsg::ref_ptr<vsg::ColorBlendState> weatherReflectionBlend() { return weatherLayerBlend(true); }

namespace {
constexpr uint32_t captureWidth=128, captureHeight=64;
constexpr uint32_t lightWidth=64, lightHeight=32, lightLayers=7;

struct Recorded : vsg::Inherit<vsg::Command, Recorded> {
    std::shared_ptr<std::atomic<uint64_t>> count;
    void record(vsg::CommandBuffer &) const override { count->fetch_add(1); }
};

class SkyLightingFilter : public vsg::Inherit<vsg::Command,SkyLightingFilter> {
public:
    SkyLightingFilter(vsg::ImageInfo* source,vsg::ImageInfo* light)
        :source_(vsg::DescriptorImage::create(vsg::ref_ptr<vsg::ImageInfo>(source),0)),
         light_(vsg::DescriptorImage::create(vsg::ref_ptr<vsg::ImageInfo>(light),1,0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)) {}

    void compile(vsg::Context& context) override {
        if(compute_)return;
        source_->compile(context);
        light_->compile(context);
        const auto id=context.deviceID;
        const auto& source=*source_->imageInfoList.front();
        const auto& light=*light_->imageInfoList.front();
        constexpr auto stage=VK_SHADER_STAGE_COMPUTE_BIT;
        const VkDescriptorSetLayoutBinding bindings[]{
            {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,stage,nullptr},
            {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,stage,nullptr}};
        const auto shader=vsgraysim::earth::earthShaderCode("sky_lighting.comp");
        auto compute=std::make_unique<vsgraysim::render::VulkanComputeDispatch>(*context.device,shader.words,bindings,1);
        const VkDescriptorImageInfo images[]{
            {source.sampler->vk(id),source.imageView->vk(id),source.imageLayout},
            {VK_NULL_HANDLE,light.imageView->vk(id),light.imageLayout}};
        compute->update(0,images);
        image_=light.imageView->image->vk(id);
        compute_=std::move(compute);
    }

    void record(vsg::CommandBuffer& command) const override {
        constexpr auto consumers=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        VkImageMemoryBarrier write{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        write.srcAccessMask=VK_ACCESS_SHADER_READ_BIT;
        write.dstAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        write.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        write.newLayout=VK_IMAGE_LAYOUT_GENERAL;
        write.srcQueueFamilyIndex=write.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        write.image=image_;
        write.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,lightLayers};
        vkCmdPipelineBarrier(command,consumers,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,
            0,nullptr,0,nullptr,1,&write);
        compute_->bind(command);
        compute_->dispatch(command,0,{lightWidth/8,lightHeight/8,lightLayers});
        auto read=write;
        read.oldLayout=VK_IMAGE_LAYOUT_GENERAL;
        read.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        read.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,consumers,0,
            0,nullptr,0,nullptr,1,&read);
    }

private:
    vsg::ref_ptr<vsg::DescriptorImage> source_,light_;
    VkImage image_=VK_NULL_HANDLE;
    std::unique_ptr<vsgraysim::render::VulkanComputeDispatch> compute_;
};
} // namespace

void prepareSkyLighting(vsg::Device& device,CloudGpuResources& resources) {
    prepareCloudSurfaceShadow(device,resources);
    if (!resources.atmosphere) resources.atmosphere=createReferenceAtmosphereLut();
    if (resources.reflection->imageLayout==VK_IMAGE_LAYOUT_GENERAL) return;
    const int family=device.getPhysicalDevice()->getQueueFamily(VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT);
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(*device.getPhysicalDevice(), VK_FORMAT_R16G16B16A16_SFLOAT, &format);
    const auto required=VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    const bool filtered=family>=0&&device.getQueue(family)&&!std::getenv("VSGRAYSIM_REFERENCE_SKY_LIGHTING") &&
        (format.optimalTilingFeatures&required)==required;
    if (!filtered && std::getenv("VSGRAYSIM_OCEAN_NO_REFLECTION")) return;
    // VSG uploads a defined initial value when the first consumer compiles.
    // This also covers consumers mounted while Earth data loads asynchronously.
    auto emptyRadiance=vsg::usvec4Array2D::create(captureWidth,captureHeight,vsg::usvec4{});
    emptyRadiance->properties.format=VK_FORMAT_R16G16B16A16_SFLOAT;
    auto image=vsg::Image::create(emptyRadiance);
    image->usage|=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    auto sampler = vsg::Sampler::create();
    sampler->addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sampler->addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler->maxLod = 0;
    resources.reflection->sampler=sampler;
    resources.reflection->imageView=vsg::ImageView::create(image);
    resources.reflection->imageLayout=VK_IMAGE_LAYOUT_GENERAL;
    if (filtered) {
        auto emptyLighting=vsg::usvec4Array3D::create(lightWidth,lightHeight,lightLayers,vsg::usvec4{});
        emptyLighting->properties.format=VK_FORMAT_R16G16B16A16_SFLOAT;
        emptyLighting->properties.imageViewType=VK_IMAGE_VIEW_TYPE_2D_ARRAY;
        auto light=vsg::Image::create(emptyLighting);
        light->usage|=VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        resources.skyLighting->imageView=vsg::ImageView::create(light);
        resources.skyLighting->sampler=sampler;
        resources.skyLighting->imageLayout=VK_IMAGE_LAYOUT_GENERAL;
    }
}

WeatherReflection::WeatherReflection(vsg::Device *device, std::shared_ptr<CloudGpuResources> resources)
    : resources_(std::move(resources)), device_(device) {
    commands=vsg::Switch::create();
    if (!device) return;
    prepareSkyLighting(*device,*resources_);
    if(resources_->reflection->imageLayout!=VK_IMAGE_LAYOUT_GENERAL)device_=nullptr;
    filtered_=resources_->skyLighting->imageLayout==VK_IMAGE_LAYOUT_GENERAL;
}
void WeatherReflection::setDraw(vsg::ref_ptr<vsg::Node> draw) {
    if (!device_ || !resources_->reflection || !resources_->reflection->imageView)
        return;
    auto view = resources_->reflection->imageView;
    auto device = device_;
    // During asynchronous Earth loading a surface may compile the sky
    // descriptor before the capture framebuffer is attached.
    view->image->compile(device);
    if (!view->image->getDeviceMemory(device->deviceID)) {
        const auto result=view->image->allocateAndBindMemory(device);
        if (result!=VK_SUCCESS) throw vsg::Exception{"bind sky reflection image",result};
    }
    view->compile(device);
    vsg::RenderPass::Attachments attachments(1);
    auto &a = attachments[0];
    a.format = view->image->format;
    a.samples = VK_SAMPLE_COUNT_1_BIT;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    a.finalLayout = VK_IMAGE_LAYOUT_GENERAL;
    vsg::SubpassDescription sub;
    sub.colorAttachments.push_back({0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL});
    vsg::SubpassDependency before{};
    before.srcSubpass = VK_SUBPASS_EXTERNAL;
    before.dstSubpass = 0;
    before.srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    before.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    before.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    before.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vsg::SubpassDependency after{};
    after.srcSubpass = 0;
    after.dstSubpass = VK_SUBPASS_EXTERNAL;
    after.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    after.dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    after.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    after.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    auto pass = vsg::RenderPass::create(device, attachments, vsg::RenderPass::Subpasses{sub},
                                        vsg::RenderPass::Dependencies{before, after});
    auto graph = vsgraysim::render::VsgRenderScope::create();
    graph->framebuffer = vsg::Framebuffer::create(pass, vsg::ImageViews{view}, captureWidth, captureHeight, 1);
    graph->renderArea = {{0, 0}, {captureWidth, captureHeight}};
    graph->viewportState = vsg::ViewportState::create(VkExtent2D{captureWidth, captureHeight});
    graph->clearValues.resize(1);
    graph->clearValues[0].color = {{0, 0, 0, 0}};
    auto group = vsg::Group::create();
    group->addChild(graph);
    auto probeCamera=vsg::Camera::create(vsg::Perspective::create(),vsg::LookAt::create(),graph->viewportState);
    graph->addChild(vsg::View::create(probeCamera,draw,vsg::ViewFeatures(0)));
    if(filtered_)group->addChild(SkyLightingFilter::create(resources_->reflection.get(),resources_->skyLighting.get()));
    auto mark = Recorded::create();
    mark->count = recorded_;
    group->addChild(mark);
    commands->addChild(true, group);
}
void WeatherReflection::update(const VoxelWeatherFrame &f,bool defer) {
    auto recorded = recorded_->load();
    if (recorded != lastRecord_) {
        previous_ = pending_;
        valid_ = true;
        lastRecord_ = recorded;
    }
    const bool ocean=f.ocean && !std::getenv("VSGRAYSIM_OCEAN_NO_REFLECTION");
    const bool enabled=!commands->children.empty() && (filtered_ || ocean);
    // A weather transition changes float parameters each simulation tick.
    // The periodic refresh handles small changes and cloud advection, while
    // a material jump or time scrub still refreshes the probe immediately.
    const auto altered=[&](float value,float previous,float threshold) {
        return std::abs(value-previous)>(filtered_?threshold:0.f);
    };
    const bool changed =
        !valid_ || std::abs(f.seconds - previous_.seconds) >= .25 || f.seconds < previous_.seconds ||
        vsg::length(f.eye - previous_.eye) > 12. || vsg::length(f.sun - previous_.sun) > .00002f ||
        vsg::length(f.moon - previous_.moon) > .00002f ||
        std::abs(f.moonPhase - previous_.moonPhase) > 1e-5f || altered(f.cover,previous_.cover,.015f) ||
        f.clouds != previous_.clouds || f.cloudAnchor != previous_.cloudAnchor ||
        f.overcast != previous_.overcast || altered(f.overcastAmount,previous_.overcastAmount,.018f) ||
        f.displayAtmosphere != previous_.displayAtmosphere ||
        altered(f.turbidity,previous_.turbidity,.02f) || altered(f.windSpeed,previous_.windSpeed,.4f) ||
        vsg::length(f.windAxis-previous_.windAxis)>(filtered_?.02:0.) ||
        altered(f.cloudBase,previous_.cloudBase,15.f) || altered(f.cloudHeight,previous_.cloudHeight,25.f) ||
        altered(f.opticalDepth,previous_.opticalDepth,.3f) || altered(f.asymmetry,previous_.asymmetry,.01f) ||
        altered(f.fogVisibility,previous_.fogVisibility,std::max(40.f,.035f*previous_.fogVisibility)) ||
        altered(f.fogHeight,previous_.fogHeight,5.f) ||
        (f.fogVisibility > 0 && vsg::length(f.fogLight - previous_.fogLight) > .002f) ||
        altered(f.rain,previous_.rain,.018f) || altered(f.snow,previous_.snow,.018f) || f.seaLevel != previous_.seaLevel ||
        f.cloudRadius != previous_.cloudRadius || f.cloudObjects != previous_.cloudObjects;
    const bool capture=enabled&&changed&&(!defer||!valid_);
    commands->setAllChildren(capture);
    if (capture)
        pending_ = f;
    (*resources_->reflectionState)[0]=vsg::vec4(enabled&&ocean?1.f:0.f,enabled&&filtered_?1.f:0.f,0.f,float(recorded));
    const auto& committed=capture?f:previous_;
    (*resources_->reflectionState)[1]=vsg::vec4(vsg::vec3(committed.eye),0);
    (*resources_->reflectionState)[2]=vsg::vec4(committed.sun,0);
    (*resources_->reflectionState)[3]=vsg::vec4(committed.moon,0);
    resources_->reflectionState->dirty();
    if (!enabled)
        valid_ = false;
}
} // namespace rockyenv
