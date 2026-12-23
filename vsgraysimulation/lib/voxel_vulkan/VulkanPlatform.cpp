#include "VulkanPipelineCache.h"
#include "tasks/GpuDevices.h"
#include <vsgraysim/render/VulkanPlatform.h>
#include <algorithm>
#include <array>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

namespace vsgraysim::render {
namespace {
void check(VkResult result,const char* operation) {
    if(result!=VK_SUCCESS)throw std::runtime_error(std::string(operation)+" (VkResult "+std::to_string(result)+")");
}

template<class T,class Enumerate>
std::vector<T> enumerate(Enumerate&& query,const char* context) {
    for(;;) {
        uint32_t count=0;
        check(query(&count,static_cast<T*>(nullptr)),context);
        if(!count)return {};
        std::vector<T> values(count);
        const auto result=query(&count,values.data());
        if(result==VK_INCOMPLETE)continue;
        check(result,context);
        values.resize(count);
        return values;
    }
}
}

VulkanInstance::VulkanInstance(std::span<const char* const> extensions,bool validation) {
    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.pApplicationName="vsgraysimulation";
    application.pEngineName="Voxel Vulkan";
    application.apiVersion=apiVersion;
    VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    info.pApplicationInfo=&application;
    const char* layer="VK_LAYER_KHRONOS_validation";
    if(validation) {
        const auto layers=enumerate<VkLayerProperties>(vkEnumerateInstanceLayerProperties,"enumerate validation layers");
        if(std::none_of(layers.begin(),layers.end(),[&](const auto& l){return std::string_view(l.layerName)==layer;}))
            throw std::runtime_error("requested Vulkan validation layer is unavailable");
        info.enabledLayerCount=1;info.ppEnabledLayerNames=&layer;
    }
    info.enabledExtensionCount=uint32_t(extensions.size());
    info.ppEnabledExtensionNames=extensions.data();
    check(vkCreateInstance(&info,nullptr,&instance_),"create voxel Vulkan instance");
}
VulkanInstance::VulkanInstance(VkInstance borrowed):instance_(borrowed),ownsInstance_(false) {
    if(!instance_)throw std::invalid_argument("invalid borrowed Vulkan instance");
}
VulkanInstance::~VulkanInstance() {if(ownsInstance_)vkDestroyInstance(instance_,nullptr);}

VulkanSurface::VulkanSurface(std::shared_ptr<VulkanInstance> instance,VkSurfaceKHR surface,bool ownsSurface)
    :instance_(std::move(instance)),surface_(surface),ownsSurface_(ownsSurface) {
    if(!instance_||!surface_)throw std::invalid_argument("invalid Vulkan surface owner");
}
VulkanSurface::~VulkanSurface() {if(ownsSurface_)vkDestroySurfaceKHR(instance_->vk(),surface_,nullptr);}

VulkanAdapter selectVulkanAdapter(VkInstance instance,VkSurfaceKHR surface,VkPhysicalDevice prefer) {
    VulkanAdapter selected{};
    int best=-1;
    const auto devices=enumerate<VkPhysicalDevice>(
        [instance](auto* size,auto* values){return vkEnumeratePhysicalDevices(instance,size,values);},
        "enumerate Vulkan physical devices");
    for(const auto device:devices) {
        if(prefer&&device!=prefer)continue;
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(device,&properties);
        if(properties.apiVersion<VulkanInstance::apiVersion)continue;
        if(surface) {
            const auto extensions=enumerate<VkExtensionProperties>([device](auto* count,auto* values) {
                return vkEnumerateDeviceExtensionProperties(device,nullptr,count,values);
            },"query Vulkan presentation extensions");
            if(std::none_of(extensions.begin(),extensions.end(),[](const auto& extension) {
                return std::string_view(extension.extensionName)==VK_KHR_SWAPCHAIN_EXTENSION_NAME;
            }))continue;
        }
        uint32_t count=0;
        vkGetPhysicalDeviceQueueFamilyProperties(device,&count,nullptr);
        std::vector<VkQueueFamilyProperties> queues(count);
        vkGetPhysicalDeviceQueueFamilyProperties(device,&count,queues.data());
        VulkanAdapter option{device};
        constexpr auto required=VK_QUEUE_GRAPHICS_BIT|VK_QUEUE_COMPUTE_BIT;
        for(uint32_t i=0;i<count;++i) {
            if(queues[i].queueCount==0)continue;
            VkBool32 canPresent=VK_FALSE;
            if(surface)check(vkGetPhysicalDeviceSurfaceSupportKHR(device,i,surface,&canPresent),"query surface queue");
            const bool graphics=(queues[i].queueFlags&required)==required;
            if(graphics&&(!surface||canPresent)) {
                option.graphics=i;
                option.present=surface?i:VK_QUEUE_FAMILY_IGNORED;
                break;
            }
            if(graphics&&option.graphics==VK_QUEUE_FAMILY_IGNORED)option.graphics=i;
            if(canPresent&&option.present==VK_QUEUE_FAMILY_IGNORED)option.present=i;
        }
        if(option.graphics==VK_QUEUE_FAMILY_IGNORED||(surface&&option.present==VK_QUEUE_FAMILY_IGNORED))continue;
        for(uint32_t i=0;i<count;++i) {
            const auto flags=queues[i].queueFlags;
            if(queues[i].queueCount&&(flags&VK_QUEUE_TRANSFER_BIT)&&!(flags&required)) {
                option.transfer=i;
                break;
            }
        }
        for(uint32_t i=0;i<count;++i) {
            const auto flags=queues[i].queueFlags;
            if(queues[i].queueCount&&(flags&VK_QUEUE_COMPUTE_BIT)&&!(flags&VK_QUEUE_GRAPHICS_BIT)&&i!=option.present) {
                option.compute=i;
                break;
            }
        }
        const int score=properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU?4:
            properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU?3:
            properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU?2:
            properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU?0:1;
        if(score>best){selected=option;best=score;}
    }
    if(!selected.physical)throw std::runtime_error("no Vulkan 1.2 graphics/compute adapter for this surface");
    return selected;
}

VulkanDevice::VulkanDevice(std::shared_ptr<VulkanInstance> instance,VulkanAdapter adapter,
                           std::span<const char* const> extensions,const void* featureChain)
    :instance_(std::move(instance)) {
    universalQueues_=gpu_tasks::queueCount(adapter);
    std::array<float,8> priorities{1.f,.85f,.85f,.8f,.8f,.8f,.8f,.8f};
    std::array<VkDeviceQueueCreateInfo,4> queues{};
    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.pNext=featureChain;
    for(auto family:{adapter.graphics,adapter.present,adapter.transfer,adapter.compute}) {
        if(family==VK_QUEUE_FAMILY_IGNORED||std::any_of(queues.begin(),queues.begin()+info.queueCreateInfoCount,
            [family](const auto& q){return q.queueFamilyIndex==family;}))continue;
        auto& queue=queues[info.queueCreateInfoCount++];
        queue={VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queue.queueFamilyIndex=family;
        queue.queueCount=family==adapter.graphics?universalQueues_:1;
        queue.pQueuePriorities=priorities.data();
    }
    info.pQueueCreateInfos=queues.data();
    info.enabledExtensionCount=uint32_t(extensions.size());
    info.ppEnabledExtensionNames=extensions.data();
    check(vkCreateDevice(adapter.physical,&info,nullptr,&device_),"create voxel Vulkan device");
    detail::openPipelineCache(device_,adapter.physical);
}
VulkanDevice::~VulkanDevice() {
    detail::closePipelineCache(device_);
    vkDestroyDevice(device_,nullptr);
}

VulkanSwapchain::VulkanSwapchain(VkDevice device,VulkanAdapter adapter,std::shared_ptr<VulkanSurface> surface,
    VkExtent2D requested,VkSurfaceFormatKHR preferred,VkSwapchainKHR old)
    :device_(device),surface_(std::move(surface)) {
    const auto target=surface_->vk();
    VkSurfaceCapabilitiesKHR capabilities{};
    check(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(adapter.physical,target,&capabilities),"query swapchain capabilities");
    const auto formats=enumerate<VkSurfaceFormatKHR>([&](auto* count,auto* values){
        return vkGetPhysicalDeviceSurfaceFormatsKHR(adapter.physical,target,count,values);},"query swapchain formats");
    if(formats.empty())throw std::runtime_error("surface has no Vulkan color formats");
    const auto match=std::find_if(formats.begin(),formats.end(),[preferred](const auto& available){
        return preferred.format==available.format&&preferred.colorSpace==available.colorSpace;
    });
    format_=match==formats.end()?formats.front():*match;
    if(format_.format==VK_FORMAT_UNDEFINED)format_=preferred;
    const auto modes=enumerate<VkPresentModeKHR>([&](auto* count,auto* values){
        return vkGetPhysicalDeviceSurfacePresentModesKHR(adapter.physical,target,count,values);},"query presentation modes");
    auto mode=VK_PRESENT_MODE_FIFO_KHR;
    for(auto candidate:{VK_PRESENT_MODE_IMMEDIATE_KHR,VK_PRESENT_MODE_MAILBOX_KHR})
        if(std::find(modes.begin(),modes.end(),candidate)!=modes.end()){mode=candidate;break;}
    extent_=capabilities.currentExtent;
    if(extent_.width==std::numeric_limits<uint32_t>::max()) {
        extent_.width=std::clamp(requested.width,capabilities.minImageExtent.width,capabilities.maxImageExtent.width);
        extent_.height=std::clamp(requested.height,capabilities.minImageExtent.height,capabilities.maxImageExtent.height);
    }
    if(!extent_.width||!extent_.height)throw std::runtime_error("surface has no drawable extent");
    if(!(capabilities.supportedUsageFlags&VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT))
        throw std::runtime_error("surface does not support color rendering");
    usage_=VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|(capabilities.supportedUsageFlags&VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    minImages_=capabilities.minImageCount;
    uint32_t images=std::max(3u,minImages_);
    if(capabilities.maxImageCount)images=std::min(images,capabilities.maxImageCount);

    const std::array families{adapter.graphics,adapter.present};
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface=target;
    info.minImageCount=images;
    info.imageFormat=format_.format;
    info.imageColorSpace=format_.colorSpace;
    info.imageExtent=extent_;
    info.imageArrayLayers=1;
    info.imageUsage=usage_;
    info.imageSharingMode=adapter.graphics==adapter.present?VK_SHARING_MODE_EXCLUSIVE:VK_SHARING_MODE_CONCURRENT;
    if(info.imageSharingMode==VK_SHARING_MODE_CONCURRENT) {
        info.queueFamilyIndexCount=uint32_t(families.size());
        info.pQueueFamilyIndices=families.data();
    }
    info.preTransform=capabilities.currentTransform;
    for(auto alpha:{VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                    VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR})
        if(capabilities.supportedCompositeAlpha&alpha){info.compositeAlpha=alpha;break;}
    info.presentMode=mode;
    info.clipped=VK_TRUE;
    info.oldSwapchain=old;
    check(vkCreateSwapchainKHR(device_,&info,nullptr,&swapchain_),"create voxel swapchain");
    try {
        images_=enumerate<VkImage>([&](auto* count,auto* values){
            return vkGetSwapchainImagesKHR(device_,swapchain_,count,values);},"enumerate swapchain images");
        acquired_.resize(images_.size());
        finished_.resize(images_.size());
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        for(auto& handle:acquired_)check(vkCreateSemaphore(device_,&semaphore,nullptr,&handle),"create acquire semaphore");
        for(auto& handle:finished_)check(vkCreateSemaphore(device_,&semaphore,nullptr,&handle),"create present semaphore");
    } catch(...) {
        release();
        throw;
    }
}
VulkanSwapchain::~VulkanSwapchain(){release();}

void VulkanSwapchain::release() noexcept {
    for(auto handle:acquired_)vkDestroySemaphore(device_,handle,nullptr);
    for(auto handle:finished_)vkDestroySemaphore(device_,handle,nullptr);
    vkDestroySwapchainKHR(device_,swapchain_,nullptr);
}

VkResult VulkanSwapchain::acquire(uint32_t slot,uint32_t& image) const {
    return vkAcquireNextImageKHR(device_,swapchain_,UINT64_MAX,acquired(slot),VK_NULL_HANDLE,&image);
}
VkPresentInfoKHR VulkanSwapchain::presentInfo(const uint32_t& image) const {
    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount=1;
    present.pWaitSemaphores=&finished_.at(image);
    present.swapchainCount=1;
    present.pSwapchains=&swapchain_;
    present.pImageIndices=&image;
    return present;
}
}
