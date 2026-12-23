#include "VoxelDeviceContext.h"
#include <vsgraysim/render/NativeVoxelPresentation.h>
#include "VulkanGraphicsPipeline.h"
#include "VulkanRenderScope.h"
#include "native_voxel_present_vert.h"
#include "native_voxel_present_frag.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <string_view>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace vsgraysim::render {
namespace {

constexpr uint32_t framesInFlight=2;
constexpr VkImageSubresourceRange colorRange{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};

#if defined(VK_KHR_swapchain_maintenance1)
using PresentFenceInfo=VkSwapchainPresentFenceInfoKHR;
constexpr auto presentFenceType=VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_KHR;
#elif defined(VK_EXT_swapchain_maintenance1)
using PresentFenceInfo=VkSwapchainPresentFenceInfoEXT;
constexpr auto presentFenceType=VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT;
#endif

class VulkanFailure : public std::runtime_error {
public:
    VulkanFailure(VkResult result,const char* operation)
        :std::runtime_error(std::string(operation)+" (VkResult "+std::to_string(result)+")"),result(result) {}
    VkResult result;
};

void require(VkResult result,const char* operation) {
    if(result!=VK_SUCCESS)throw VulkanFailure(result,operation);
}

bool equalExtent(VkExtent2D a,VkExtent2D b) {
    return a.width==b.width&&a.height==b.height;
}

bool drawable(VkExtent2D extent) {
    return extent.width!=0&&extent.height!=0;
}

bool acquired(VkResult result) {
    return result==VK_SUCCESS||result==VK_SUBOPTIMAL_KHR;
}

bool presentationEnqueued(VkResult result) {
    switch(result) {
    case VK_SUCCESS:
    case VK_SUBOPTIMAL_KHR:
    case VK_ERROR_OUT_OF_DATE_KHR:
    case VK_ERROR_SURFACE_LOST_KHR:
#if defined(VK_EXT_full_screen_exclusive)
    case VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT:
#endif
#if defined(VK_EXT_present_timing)
    case VK_ERROR_PRESENT_TIMING_QUEUE_FULL_EXT:
#endif
        return true;
    default:
        return false;
    }
}

template<class T,class Query>
std::vector<T> enumerate(Query&& query,const char* operation) {
    std::vector<T> values;
    for(;;) {
        uint32_t count=0;
        require(query(&count,nullptr),operation);
        if(count==0)return {};
        values.resize(count);
        const auto result=query(&count,values.data());
        if(result==VK_INCOMPLETE)continue;
        require(result,operation);
        values.resize(count);
        return values;
    }
}

VkSurfaceFormatKHR chooseFormat(VkPhysicalDevice adapter,VkSurfaceKHR surface) {
    const auto supported=enumerate<VkSurfaceFormatKHR>([&](uint32_t* count,VkSurfaceFormatKHR* formats) {
        return vkGetPhysicalDeviceSurfaceFormatsKHR(adapter,surface,count,formats);
    },"query native voxel presentation formats");
    constexpr VkSurfaceFormatKHR preferred{VK_FORMAT_B8G8R8A8_SRGB,VK_COLOR_SPACE_SRGB_NONLINEAR_KHR};
    if(supported.size()==1&&supported.front().format==VK_FORMAT_UNDEFINED&&
        supported.front().colorSpace==preferred.colorSpace)return preferred;
    for(const auto format:{VK_FORMAT_B8G8R8A8_SRGB,VK_FORMAT_R8G8B8A8_SRGB,VK_FORMAT_A8B8G8R8_SRGB_PACK32,
            VK_FORMAT_B8G8R8A8_UNORM,VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_A8B8G8R8_UNORM_PACK32,
            VK_FORMAT_A2B10G10R10_UNORM_PACK32,VK_FORMAT_A2R10G10B10_UNORM_PACK32}) {
        const auto found=std::find_if(supported.begin(),supported.end(),[format](const auto& candidate) {
            return candidate.format==format&&candidate.colorSpace==VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        });
        if(found!=supported.end())return *found;
    }
    throw VulkanFailure(VK_ERROR_FORMAT_NOT_SUPPORTED,"select native voxel SDR presentation format");
}

bool hardwareSrgb(VkFormat format) {
    return format==VK_FORMAT_B8G8R8A8_SRGB||format==VK_FORMAT_R8G8B8A8_SRGB||
        format==VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

class ShaderModule {
public:
    ShaderModule(VkDevice device,std::span<const uint32_t> words):device(device) {
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize=words.size_bytes();
        info.pCode=words.data();
        require(vkCreateShaderModule(device,&info,nullptr,&handle),"create native voxel presentation shader");
    }
    ShaderModule(const ShaderModule&)=delete;
    ShaderModule& operator=(const ShaderModule&)=delete;
    ~ShaderModule(){vkDestroyShaderModule(device,handle,nullptr);}

    VkDevice device;
    VkShaderModule handle=VK_NULL_HANDLE;
};

VkRenderPass createRenderPass(VkDevice device,VkFormat format) {
    VkAttachmentDescription color{};
    color.format=format;
    color.samples=VK_SAMPLE_COUNT_1_BIT;
    color.loadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
    color.finalLayout=VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    const VkAttachmentReference colorReference{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount=1;
    subpass.pColorAttachments=&colorReference;
    const std::array dependencies{
        VkSubpassDependency{VK_SUBPASS_EXTERNAL,0,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,0,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_DEPENDENCY_BY_REGION_BIT},
        VkSubpassDependency{0,VK_SUBPASS_EXTERNAL,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,0,VK_DEPENDENCY_BY_REGION_BIT}};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount=1;
    info.pAttachments=&color;
    info.subpassCount=1;
    info.pSubpasses=&subpass;
    info.dependencyCount=uint32_t(dependencies.size());
    info.pDependencies=dependencies.data();
    VkRenderPass renderPass=VK_NULL_HANDLE;
    require(vkCreateRenderPass(device,&info,nullptr,&renderPass),"create native voxel presentation pass");
    return renderPass;
}

std::unique_ptr<VulkanGraphicsPipeline> createPipeline(VkDevice device,VkRenderPass pass,VkPipelineLayout layout) {
    const ShaderModule vertex(device,native_voxel_present_vert);
    const ShaderModule fragment(device,native_voxel_present_frag);
    const std::array stages{
        VkPipelineShaderStageCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,
            VK_SHADER_STAGE_VERTEX_BIT,vertex.handle,"main",nullptr},
        VkPipelineShaderStageCreateInfo{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,
            VK_SHADER_STAGE_FRAGMENT_BIT,fragment.handle,"main",nullptr}};
    const VkPipelineVertexInputStateCreateInfo inputs{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount=1;
    viewport.scissorCount=1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode=VK_POLYGON_MODE_FILL;
    raster.cullMode=VK_CULL_MODE_NONE;
    raster.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE;
    raster.lineWidth=1.f;
    VkPipelineMultisampleStateCreateInfo sample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    sample.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState attachment{};
    attachment.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|
        VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount=1;
    blend.pAttachments=&attachment;
    constexpr std::array dynamicStates{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount=uint32_t(dynamicStates.size());
    dynamic.pDynamicStates=dynamicStates.data();
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount=uint32_t(stages.size());
    info.pStages=stages.data();
    info.pVertexInputState=&inputs;
    info.pInputAssemblyState=&assembly;
    info.pViewportState=&viewport;
    info.pRasterizationState=&raster;
    info.pMultisampleState=&sample;
    info.pColorBlendState=&blend;
    info.pDynamicState=&dynamic;
    info.layout=layout;
    info.renderPass=pass;
    return std::make_unique<VulkanGraphicsPipeline>(device,info);
}

struct FrameSlot {
    VkCommandBuffer commands=VK_NULL_HANDLE;
    VkDescriptorSet source=VK_NULL_HANDLE;
    VkSemaphore acquireSemaphore=VK_NULL_HANDLE;
    VkFence acquireFence=VK_NULL_HANDLE;
    VkFence graphicsFence=VK_NULL_HANDLE;
    uint64_t sourceSerial=0;
    uint64_t provesPriorGenerations=0;
    bool acquisitionPending=false;
    bool graphicsPending=false;
};

struct PresentImage {
    VkImageView view=VK_NULL_HANDLE;
    VkFramebuffer framebuffer=VK_NULL_HANDLE;
    VkSemaphore finished=VK_NULL_HANDLE;
    VkFence presentFence=VK_NULL_HANDLE;
    bool presentPending=false;
    bool displayed=false;
};

struct Generation {
    Generation(VkDevice device,uint64_t id,VkExtent2D extent,VkSurfaceFormatKHR format)
        :device(device),id(id),extent(extent),format(format) {}
    ~Generation() {
        overlay={};
        if(commands)vkDestroyCommandPool(device,commands,nullptr);
        if(descriptors)vkDestroyDescriptorPool(device,descriptors,nullptr);
        for(const auto& slot:slots) {
            if(slot.acquireSemaphore)vkDestroySemaphore(device,slot.acquireSemaphore,nullptr);
            if(slot.acquireFence)vkDestroyFence(device,slot.acquireFence,nullptr);
            if(slot.graphicsFence)vkDestroyFence(device,slot.graphicsFence,nullptr);
        }
        for(const auto& image:images) {
            if(image.framebuffer)vkDestroyFramebuffer(device,image.framebuffer,nullptr);
            if(image.view)vkDestroyImageView(device,image.view,nullptr);
            if(image.finished)vkDestroySemaphore(device,image.finished,nullptr);
            if(image.presentFence)vkDestroyFence(device,image.presentFence,nullptr);
        }
        pipeline.reset();
        if(renderPass)vkDestroyRenderPass(device,renderPass,nullptr);
        if(swapchain)vkDestroySwapchainKHR(device,swapchain,nullptr);
    }

    VkDevice device;
    uint64_t id;
    VkExtent2D extent;
    VkSurfaceFormatKHR format;
    VkSwapchainKHR swapchain=VK_NULL_HANDLE;
    VkRenderPass renderPass=VK_NULL_HANDLE;
    VkCommandPool commands=VK_NULL_HANDLE;
    VkDescriptorPool descriptors=VK_NULL_HANDLE;
    std::unique_ptr<VulkanGraphicsPipeline> pipeline;
    NativeOverlayRecorder overlay;
    std::vector<PresentImage> images;
    std::array<FrameSlot,framesInFlight> slots{};
    uint32_t nextSlot=0;
    bool hasQueuedPresent=false;
};

VkCompositeAlphaFlagBitsKHR chooseComposition(VkCompositeAlphaFlagsKHR flags) {
    for(const auto alpha:{VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR})
        if(flags&alpha)return alpha;
    throw VulkanFailure(VK_ERROR_INITIALIZATION_FAILED,"select native voxel surface composition");
}

void transitionSource(VkCommandBuffer commands,const NativeVoxelHdrSource& source,bool forSampling) {
    if(source.layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL&&
        source.stages==VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT&&source.access==VK_ACCESS_SHADER_READ_BIT)return;
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.oldLayout=forSampling?source.layout:VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.newLayout=forSampling?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:source.layout;
    barrier.srcAccessMask=forSampling?source.access:VkAccessFlags(VK_ACCESS_SHADER_READ_BIT);
    barrier.dstAccessMask=forSampling?VkAccessFlags(VK_ACCESS_SHADER_READ_BIT):source.access;
    barrier.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.image=source.image;
    barrier.subresourceRange=colorRange;
    const auto fragmentStage=VkPipelineStageFlags(VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    vkCmdPipelineBarrier(commands,forSampling?source.stages:fragmentStage,forSampling?fragmentStage:source.stages,
        0,0,nullptr,0,nullptr,1,&barrier);
}

}

struct NativeVoxelPresentation::Impl {
    Impl(VkDevice device,VulkanAdapter adapter,std::shared_ptr<VulkanSurface> target,bool presentFences)
        :device(device),adapter(adapter),surface(std::move(target)),presentFences(presentFences) {
        if(!device||!adapter.physical||adapter.graphics==VK_QUEUE_FAMILY_IGNORED||
            adapter.present==VK_QUEUE_FAMILY_IGNORED||!surface)
            throw std::invalid_argument("native voxel presentation needs a surface and enabled Vulkan graphics/present queues");
#if !defined(VK_KHR_swapchain_maintenance1) && !defined(VK_EXT_swapchain_maintenance1)
        if(presentFences)throw std::invalid_argument("presentation fences require Vulkan swapchain maintenance headers");
#endif
        validateSurface(*surface);
        vkGetDeviceQueue(device,adapter.graphics,0,&graphicsQueue);
        vkGetDeviceQueue(device,adapter.present,0,&presentQueue);
        try {
            VkDescriptorSetLayoutBinding bindings[]{
                {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
                {1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}};
            VkDescriptorSetLayoutCreateInfo descriptors{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
            descriptors.bindingCount=2;
            descriptors.pBindings=bindings;
            require(vkCreateDescriptorSetLayout(device,&descriptors,nullptr,&setLayout),
                "create native voxel presentation descriptor layout");
            const VkPushConstantRange parameters{VK_SHADER_STAGE_FRAGMENT_BIT,0,5*sizeof(float)};
            VkPipelineLayoutCreateInfo pipeline{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            pipeline.setLayoutCount=1;
            pipeline.pSetLayouts=&setLayout;
            pipeline.pushConstantRangeCount=1;
            pipeline.pPushConstantRanges=&parameters;
            require(vkCreatePipelineLayout(device,&pipeline,nullptr,&layout),"create native voxel presentation layout");
            VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
            samplerInfo.magFilter=VK_FILTER_NEAREST;
            samplerInfo.minFilter=VK_FILTER_NEAREST;
            samplerInfo.mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST;
            samplerInfo.addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            samplerInfo.addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            samplerInfo.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
            require(vkCreateSampler(device,&samplerInfo,nullptr,&sampler),"create native voxel presentation sampler");
        } catch(...) {
            destroyLayout();
            throw;
        }
    }

    ~Impl() {
        releaseGenerations();
        destroyLayout();
    }

    void validateSurface(const VulkanSurface& target) const {
        VkBool32 supported=VK_FALSE;
        require(vkGetPhysicalDeviceSurfaceSupportKHR(adapter.physical,adapter.present,target.vk(),&supported),
            "query native voxel presentation queue");
        if(!supported)throw VulkanFailure(VK_ERROR_INITIALIZATION_FAILED,"select native voxel presentation queue");
    }

    void destroyLayout() noexcept {
        if(sampler)vkDestroySampler(device,sampler,nullptr);
        if(layout)vkDestroyPipelineLayout(device,layout,nullptr);
        if(setLayout)vkDestroyDescriptorSetLayout(device,setLayout,nullptr);
    }

    bool poll(VkFence fence,bool& pending) const {
        if(!pending)return true;
        const auto result=vkGetFenceStatus(device,fence);
        if(result==VK_NOT_READY)return false;
        require(result,"poll native voxel presentation fence");
        pending=false;
        return true;
    }

    bool pollSlot(FrameSlot& slot,uint64_t graphicsTimeout) {
        const bool acquisitionReady=poll(slot.acquireFence,slot.acquisitionPending);
        if(acquisitionReady) {
            provenGeneration=std::max(provenGeneration,slot.provesPriorGenerations);
            slot.provesPriorGenerations=0;
        }
        if(slot.graphicsPending&&graphicsTimeout) {
            const auto result=vkWaitForFences(device,1,&slot.graphicsFence,VK_TRUE,graphicsTimeout);
            if(result!=VK_TIMEOUT)require(result,"wait for native voxel presentation slot");
        }
        const bool graphicsReady=poll(slot.graphicsFence,slot.graphicsPending);
        if(graphicsReady)completedSource=std::max(completedSource,slot.sourceSerial);
        return acquisitionReady&&graphicsReady;
    }

    void collectRetired() {
        if(active)for(auto& slot:active->slots)pollSlot(slot,0);
        std::erase_if(retired,[this](const auto& generation) {
            bool complete=true;
            for(auto& slot:generation->slots)if(!pollSlot(slot,0))complete=false;
            if(!complete)return false;
            if(!generation->hasQueuedPresent)return true;
            if(!presentFences)return generation->id<provenGeneration;
            for(auto& image:generation->images)if(!poll(image.presentFence,image.presentPending))complete=false;
            return complete;
        });
    }

    void releaseGenerations() noexcept {
        bool waitLegacyQueue=false;
        const auto wait=[&](const auto& generation) {
            if(!generation)return;
            for(auto& slot:generation->slots) {
                if(slot.acquisitionPending)vkWaitForFences(device,1,&slot.acquireFence,VK_TRUE,UINT64_MAX);
                if(slot.graphicsPending)vkWaitForFences(device,1,&slot.graphicsFence,VK_TRUE,UINT64_MAX);
            }
            if(presentFences) {
                for(auto& image:generation->images)
                    if(image.presentPending)vkWaitForFences(device,1,&image.presentFence,VK_TRUE,UINT64_MAX);
            } else {
                waitLegacyQueue|=generation->hasQueuedPresent&&generation->id>=provenGeneration;
            }
        };
        wait(active);
        for(const auto& generation:retired)wait(generation);
        if(waitLegacyQueue){std::lock_guard guard(*queueLock);vkQueueWaitIdle(presentQueue);}
        completedSource=lastSourceSerial;
        active.reset();
        retired.clear();
    }

    VkResult createGeneration(VkExtent2D requested) {
        VkSurfaceCapabilitiesKHR capabilities{};
        require(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(adapter.physical,surface->vk(),&capabilities),
            "query native voxel surface capabilities");
        VkExtent2D extent=capabilities.currentExtent;
        if(extent.width==UINT32_MAX) {
            extent.width=std::clamp(requested.width,capabilities.minImageExtent.width,capabilities.maxImageExtent.width);
            extent.height=std::clamp(requested.height,capabilities.minImageExtent.height,capabilities.maxImageExtent.height);
        }
        if(!drawable(extent))return VK_NOT_READY;
        if(!(capabilities.supportedUsageFlags&VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
            return VK_ERROR_FORMAT_NOT_SUPPORTED;
        const auto format=chooseFormat(adapter.physical,surface->vk());
        auto generation=std::make_unique<Generation>(device,++lastGeneration,extent,format);
        const std::array families{adapter.graphics,adapter.present};
        auto requestedImages=std::max(3u,capabilities.minImageCount);
        if(capabilities.maxImageCount)requestedImages=std::min(requestedImages,capabilities.maxImageCount);
        VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        info.surface=surface->vk();
        info.minImageCount=requestedImages;
        info.imageFormat=format.format;
        info.imageColorSpace=format.colorSpace;
        info.imageExtent=extent;
        info.imageArrayLayers=1;
        info.imageUsage=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        info.imageSharingMode=VK_SHARING_MODE_EXCLUSIVE;
        if(adapter.graphics!=adapter.present) {
            info.imageSharingMode=VK_SHARING_MODE_CONCURRENT;
            info.queueFamilyIndexCount=uint32_t(families.size());
            info.pQueueFamilyIndices=families.data();
        }
        info.preTransform=capabilities.currentTransform;
        info.compositeAlpha=chooseComposition(capabilities.supportedCompositeAlpha);
        info.presentMode=VK_PRESENT_MODE_FIFO_KHR;
        // Keep the latest completed view when the compositor misses a refresh.
        // FIFO remains available for frame-by-frame playback and unsupported WSI.
        if(const auto* mode=std::getenv("VSGRAYSIM_PRESENT_MODE");!mode||std::string_view(mode)=="mailbox") {
            const auto supported=enumerate<VkPresentModeKHR>([&](uint32_t* count,VkPresentModeKHR* modes) {
                return vkGetPhysicalDeviceSurfacePresentModesKHR(adapter.physical,surface->vk(),count,modes);
            },"query native presentation modes");
            if(std::find(supported.begin(),supported.end(),VK_PRESENT_MODE_MAILBOX_KHR)!=supported.end())
                info.presentMode=VK_PRESENT_MODE_MAILBOX_KHR;
        }
        info.clipped=VK_TRUE;
        if(active) {
            // Vulkan retires oldSwapchain even when vkCreateSwapchainKHR returns an error.
            info.oldSwapchain=active->swapchain;
            retired.push_back(std::move(active));
        }
        require(vkCreateSwapchainKHR(device,&info,nullptr,&generation->swapchain),"create native voxel presentation swapchain");
        prepareGeneration(*generation);
        active=std::move(generation);
        lastRequest=requested;
        suboptimalFrames=0;
        dirty=false;
        return VK_SUCCESS;
    }

    void prepareGeneration(Generation& generation) {
        generation.renderPass=createRenderPass(device,generation.format.format);
        generation.pipeline=createPipeline(device,generation.renderPass,layout);
        const auto handles=enumerate<VkImage>([&](uint32_t* count,VkImage* images) {
            return vkGetSwapchainImagesKHR(device,generation.swapchain,count,images);
        },"enumerate native voxel presentation images");
        if(handles.empty())throw VulkanFailure(VK_ERROR_INITIALIZATION_FAILED,"query native voxel presentation images");
        generation.images.resize(handles.size());
        const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        const VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        for(size_t index=0;index<handles.size();++index) {
            auto& target=generation.images[index];
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image=handles[index];
            view.viewType=VK_IMAGE_VIEW_TYPE_2D;
            view.format=generation.format.format;
            view.subresourceRange=colorRange;
            require(vkCreateImageView(device,&view,nullptr,&target.view),"create native voxel presentation view");
            VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            framebuffer.renderPass=generation.renderPass;
            framebuffer.attachmentCount=1;
            framebuffer.pAttachments=&target.view;
            framebuffer.width=generation.extent.width;
            framebuffer.height=generation.extent.height;
            framebuffer.layers=1;
            require(vkCreateFramebuffer(device,&framebuffer,nullptr,&target.framebuffer),
                "create native voxel presentation framebuffer");
            require(vkCreateSemaphore(device,&semaphore,nullptr,&target.finished),"create native voxel present semaphore");
            if(presentFences)require(vkCreateFence(device,&fence,nullptr,&target.presentFence),
                "create native voxel present fence");
        }
        VkCommandPoolCreateInfo commands{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        commands.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        commands.queueFamilyIndex=adapter.graphics;
        require(vkCreateCommandPool(device,&commands,nullptr,&generation.commands),
            "create native voxel presentation command pool");
        VkCommandBufferAllocateInfo commandAllocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        commandAllocation.commandPool=generation.commands;
        commandAllocation.commandBufferCount=framesInFlight;
        std::array<VkCommandBuffer,framesInFlight> buffers{};
        require(vkAllocateCommandBuffers(device,&commandAllocation,buffers.data()),
            "allocate native voxel presentation commands");
        const VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,2*framesInFlight};
        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets=framesInFlight;
        pool.poolSizeCount=1;
        pool.pPoolSizes=&poolSize;
        require(vkCreateDescriptorPool(device,&pool,nullptr,&generation.descriptors),
            "create native voxel presentation descriptor pool");
        std::array<VkDescriptorSetLayout,framesInFlight> layouts{};
        layouts.fill(setLayout);
        VkDescriptorSetAllocateInfo allocation{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocation.descriptorPool=generation.descriptors;
        allocation.descriptorSetCount=framesInFlight;
        allocation.pSetLayouts=layouts.data();
        std::array<VkDescriptorSet,framesInFlight> sources{};
        require(vkAllocateDescriptorSets(device,&allocation,sources.data()),
            "allocate native voxel presentation descriptors");
        for(uint32_t index=0;index<framesInFlight;++index) {
            auto& slot=generation.slots[index];
            slot.commands=buffers[index];
            slot.source=sources[index];
            require(vkCreateSemaphore(device,&semaphore,nullptr,&slot.acquireSemaphore),
                "create native voxel acquire semaphore");
            require(vkCreateFence(device,&fence,nullptr,&slot.acquireFence),"create native voxel acquire fence");
            require(vkCreateFence(device,&fence,nullptr,&slot.graphicsFence),"create native voxel presentation graphics fence");
        }
    }

    void record(const Generation& generation,const PresentImage& target,const FrameSlot& slot,
        const NativeVoxelHdrSource& source) const {
        const VkDescriptorImageInfo sources[]{
            {sampler,source.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {sampler,source.displayOverlay?source.displayOverlay:source.view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        const VkWriteDescriptorSet writes[]{
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,slot.source,0,0,1,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&sources[0],nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,slot.source,1,0,1,
                VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&sources[1],nullptr,nullptr}};
        vkUpdateDescriptorSets(device,2,writes,0,nullptr);
        require(vkResetCommandBuffer(slot.commands,0),"reset native voxel presentation command buffer");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        require(vkBeginCommandBuffer(slot.commands,&begin),"record native voxel presentation command buffer");
        const VkRect2D area{{0,0},generation.extent};
        const VkViewport viewport{0.f,0.f,float(area.extent.width),float(area.extent.height),0.f,1.f};
        const float sourceAspect=float(source.extent.width)/float(source.extent.height);
        const float screenAspect=viewport.width/viewport.height;
        const std::array toneMapping{source.exposure,hardwareSrgb(generation.format.format)?0.f:1.f,
            std::max(1.f,screenAspect/sourceAspect),std::max(1.f,sourceAspect/screenAspect),
            source.displayLinear?-1.f:(source.displayOverlay?1.f:0.f)};

        transitionSource(slot.commands,source,true);
        beginVoxelRenderScope(slot.commands,generation.renderPass,target.framebuffer,area);
        vkCmdBindPipeline(slot.commands,VK_PIPELINE_BIND_POINT_GRAPHICS,generation.pipeline->handle());
        vkCmdSetViewport(slot.commands,0,1,&viewport);
        vkCmdSetScissor(slot.commands,0,1,&area);
        vkCmdBindDescriptorSets(slot.commands,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&slot.source,0,nullptr);
        vkCmdPushConstants(slot.commands,layout,VK_SHADER_STAGE_FRAGMENT_BIT,0,
            uint32_t(toneMapping.size()*sizeof(float)),toneMapping.data());
        vkCmdDraw(slot.commands,3,1,0,0);
        if(generation.overlay)generation.overlay(slot.commands,generation.extent);
        vkCmdEndRenderPass(slot.commands);
        transitionSource(slot.commands,source,false);
        require(vkEndCommandBuffer(slot.commands),"finish native voxel presentation command buffer");
    }

    VkResult submit(Generation& generation,FrameSlot& slot,uint32_t index,const NativeVoxelHdrSource& source) {
        auto& target=generation.images.at(index);
        if(target.presentPending) {
            require(vkWaitForFences(device,1,&target.presentFence,VK_TRUE,UINT64_MAX),
                "wait for previous native voxel present on this image");
            target.presentPending=false;
        }
        if(target.presentFence)
            require(vkResetFences(device,1,&target.presentFence),"reset native voxel present fence");
        if(overlayFactory&&!generation.overlay)
            generation.overlay=overlayFactory({adapter.physical,device,graphicsQueue,adapter.graphics,
                uint32_t(generation.images.size()),uint32_t(generation.slots.size()),
                generation.renderPass,generation.format.format,queueLock});
        record(generation,target,slot,source);
        require(vkResetFences(device,1,&slot.graphicsFence),"reset native voxel presentation graphics fence");
        const std::array waits{slot.acquireSemaphore,source.ready};
        const std::array<VkPipelineStageFlags,2> stages{VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT};
        VkSubmitInfo graphics{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        graphics.waitSemaphoreCount=source.ready?2:1;
        graphics.pWaitSemaphores=waits.data();
        graphics.pWaitDstStageMask=stages.data();
        graphics.commandBufferCount=1;
        graphics.pCommandBuffers=&slot.commands;
        graphics.signalSemaphoreCount=1;
        graphics.pSignalSemaphores=&target.finished;
        {
            std::lock_guard guard(*queueLock);
            require(vkQueueSubmit(graphicsQueue,1,&graphics,slot.graphicsFence),"submit native voxel presentation commands");
        }
        slot.graphicsPending=true;
        slot.sourceSerial=++lastSourceSerial;
        VkPresentInfoKHR presentInfo{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        presentInfo.waitSemaphoreCount=1;
        presentInfo.pWaitSemaphores=&target.finished;
        presentInfo.swapchainCount=1;
        presentInfo.pSwapchains=&generation.swapchain;
        presentInfo.pImageIndices=&index;
#if defined(VK_KHR_swapchain_maintenance1) || defined(VK_EXT_swapchain_maintenance1)
        PresentFenceInfo fenceInfo{presentFenceType};
        if(presentFences) {
            fenceInfo.swapchainCount=1;
            fenceInfo.pFences=&target.presentFence;
            presentInfo.pNext=&fenceInfo;
        }
#endif
        if(beforePresent)beforePresent(callbackContext);
        VkResult result;
        {std::lock_guard guard(*queueLock);result=vkQueuePresentKHR(presentQueue,&presentInfo);}
        if(afterPresent)afterPresent(callbackContext);
        if(presentationEnqueued(result)) {
            generation.hasQueuedPresent=true;
            target.presentPending=presentFences;
            target.displayed=acquired(result);
        }
        return result;
    }

    NativeVoxelPresentResult present(VkExtent2D requested,const NativeVoxelHdrSource& source,uint64_t timeout) {
        auto result=currentResult(VK_NOT_READY);
        if(deviceLost){result.status=VK_ERROR_DEVICE_LOST;return result;}
        if(!drawable(requested)){result.extent={};result.suspended=true;return result;}
        if(!source.image||!source.view||!drawable(source.extent)||!source.stages||
            source.layout==VK_IMAGE_LAYOUT_UNDEFINED||source.layout==VK_IMAGE_LAYOUT_PREINITIALIZED||
            !std::isfinite(source.exposure)||source.exposure<0.f)
            throw std::invalid_argument("invalid native voxel HDR presentation source");
        try {
            collectRetired();
            if(!active||dirty||!equalExtent(requested,lastRequest)) {
                const auto created=createGeneration(requested);
                if(created!=VK_SUCCESS) {
                    result.status=created;
                    result.suspended=created==VK_NOT_READY;
                    if(result.suspended)result.extent={};
                    return result;
                }
            }
            auto& generation=*active;
            result=currentResult(VK_NOT_READY);
            auto& slot=generation.slots[generation.nextSlot];
            if(!pollSlot(slot,timeout))return result;
            require(vkResetFences(device,1,&slot.acquireFence),"reset native voxel acquire fence");
            uint32_t index=0;
            const auto acquiredStatus=vkAcquireNextImageKHR(device,generation.swapchain,timeout,
                slot.acquireSemaphore,slot.acquireFence,&index);
            if(!acquired(acquiredStatus)) {
                result.status=acquiredStatus;
                noteStatus(acquiredStatus);
                return result;
            }
            slot.acquisitionPending=true;
            // Successful reacquisition and fence completion prove the prior presentation is finished.
            if(generation.images.at(index).displayed)slot.provesPriorGenerations=generation.id;
            generation.nextSlot=(generation.nextSlot+1)%framesInFlight;
            result.status=submit(generation,slot,index,source);
            result.submissionSerial=slot.sourceSerial;
            if(result.status==VK_SUCCESS&&acquiredStatus==VK_SUBOPTIMAL_KHR)result.status=VK_SUBOPTIMAL_KHR;
            noteStatus(result.status);
        } catch(const VulkanFailure& failure) {
            result.status=failure.result;
            dirty=true;
            noteStatus(failure.result);
        } catch(...) {
            dirty=true;
            throw;
        }
        return result;
    }

    void noteStatus(VkResult status) {
        if(status==VK_ERROR_DEVICE_LOST)deviceLost=true;
        if(status==VK_SUBOPTIMAL_KHR) {
            // Let a transient resize complete a few presentations before replacing the chain again.
            if(++suboptimalFrames>=3)dirty=true;
            return;
        }
        if(status==VK_SUCCESS)suboptimalFrames=0;
        if(status!=VK_SUCCESS&&status!=VK_NOT_READY&&status!=VK_TIMEOUT)dirty=true;
    }

    NativeVoxelPresentResult currentResult(VkResult status) const {
        NativeVoxelPresentResult result;
        result.status=status;
        if(active) {
            result.extent=active->extent;
            result.generation=active->id;
        }
        return result;
    }

    VkResult waitForSource(uint64_t serial,uint64_t timeout) {
        if(serial>lastSourceSerial)throw std::invalid_argument("unknown native voxel presentation submission");
        if(serial<=completedSource)return VK_SUCCESS;
        if(deviceLost)return VK_ERROR_DEVICE_LOST;
        const auto wait=[&](const auto& generation)->VkResult {
            if(!generation)return VK_NOT_READY;
            for(auto& slot:generation->slots) {
                if(slot.sourceSerial!=serial)continue;
                if(!slot.graphicsPending)return VK_SUCCESS;
                const auto result=vkWaitForFences(device,1,&slot.graphicsFence,VK_TRUE,timeout);
                if(result==VK_SUCCESS)slot.graphicsPending=false;
                return result;
            }
            return VK_NOT_READY;
        };
        auto result=wait(active);
        for(auto item=retired.begin();result==VK_NOT_READY&&item!=retired.end();++item)result=wait(*item);
        if(result==VK_SUCCESS)completedSource=std::max(completedSource,serial);
        if(result==VK_ERROR_DEVICE_LOST)deviceLost=true;
        return result;
    }

    VkDevice device;
    VulkanAdapter adapter;
    std::shared_ptr<VulkanSurface> surface;
    bool presentFences=false;
    bool deviceLost=false;
    bool dirty=true;
    std::shared_ptr<std::mutex> queueLock=VoxelDeviceContext::queueMutex(device);
    VkQueue graphicsQueue=VK_NULL_HANDLE;
    VkQueue presentQueue=VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout=VK_NULL_HANDLE;
    VkPipelineLayout layout=VK_NULL_HANDLE;
    VkSampler sampler=VK_NULL_HANDLE;
    void* callbackContext=nullptr;
    NativeOverlayFactory overlayFactory;
    NativeVoxelPresentCallback beforePresent=nullptr,afterPresent=nullptr;
    VkExtent2D lastRequest{};
    uint64_t lastGeneration=0;
    uint64_t provenGeneration=0;
    uint64_t lastSourceSerial=0;
    uint64_t completedSource=0;
    uint32_t suboptimalFrames=0;
    std::unique_ptr<Generation> active;
    std::vector<std::unique_ptr<Generation>> retired;
};

NativeVoxelPresentation::NativeVoxelPresentation(VkDevice device,VulkanAdapter adapter,
    std::shared_ptr<VulkanSurface> surface,bool presentFences)
    :impl_(std::make_unique<Impl>(device,adapter,std::move(surface),presentFences)) {}

NativeVoxelPresentation::~NativeVoxelPresentation()=default;

NativeVoxelPresentResult NativeVoxelPresentation::present(VkExtent2D extent,const NativeVoxelHdrSource& source,
    uint64_t acquireTimeoutNs) {
    return impl_->present(extent,source,acquireTimeoutNs);
}

VkResult NativeVoxelPresentation::waitForSource(uint64_t submissionSerial,uint64_t timeoutNs) {
    return impl_->waitForSource(submissionSerial,timeoutNs);
}

void NativeVoxelPresentation::replaceSurface(std::shared_ptr<VulkanSurface> target) {
    if(!target)throw std::invalid_argument("invalid native voxel replacement surface");
    impl_->validateSurface(*target);
    impl_->releaseGenerations();
    impl_->surface=std::move(target);
    impl_->dirty=true;
}

void NativeVoxelPresentation::setOverlayFactory(NativeOverlayFactory factory) {
    if(impl_->active)throw std::logic_error("install overlay before first presentation");
    impl_->overlayFactory=std::move(factory);
}
void NativeVoxelPresentation::setPresentationCallbacks(void* context,NativeVoxelPresentCallback before,
    NativeVoxelPresentCallback after) {
    impl_->callbackContext=context;
    impl_->beforePresent=before;
    impl_->afterPresent=after;
}

VkExtent2D NativeVoxelPresentation::extent() const {
    return impl_->active?impl_->active->extent:VkExtent2D{};
}

VkSurfaceFormatKHR NativeVoxelPresentation::format() const {
    return impl_->active?impl_->active->format:VkSurfaceFormatKHR{};
}

}
