#pragma once

#include <vulkan/vulkan.h>
#include <memory>
#include <span>
#include <vector>

namespace vsgraysim::render {

class VulkanInstance {
public:
    explicit VulkanInstance(std::span<const char* const> extensions={},bool validation=false);
    // The external owner keeps this instance alive while the wrapper is in use.
    explicit VulkanInstance(VkInstance borrowed);
    ~VulkanInstance();
    VulkanInstance(const VulkanInstance&)=delete;
    VulkanInstance& operator=(const VulkanInstance&)=delete;
    VkInstance vk() const {return instance_;}
    static constexpr uint32_t apiVersion=VK_API_VERSION_1_2;
private:
    VkInstance instance_=VK_NULL_HANDLE;
    bool ownsInstance_=true;
};

class VulkanSurface {
public:
    // A windowing toolkit can retain ownership of the native surface.
    VulkanSurface(std::shared_ptr<VulkanInstance>,VkSurfaceKHR,bool ownsSurface=true);
    ~VulkanSurface();
    VulkanSurface(const VulkanSurface&)=delete;
    VulkanSurface& operator=(const VulkanSurface&)=delete;
    VkSurfaceKHR vk() const {return surface_;}
    VkInstance instance() const {return instance_->vk();}
private:
    std::shared_ptr<VulkanInstance> instance_;
    VkSurfaceKHR surface_;
    bool ownsSurface_;
};

struct VulkanAdapter {
    VkPhysicalDevice physical=VK_NULL_HANDLE;
    uint32_t graphics=VK_QUEUE_FAMILY_IGNORED, present=VK_QUEUE_FAMILY_IGNORED;
    uint32_t transfer=VK_QUEUE_FAMILY_IGNORED,compute=VK_QUEUE_FAMILY_IGNORED;
};
VulkanAdapter selectVulkanAdapter(VkInstance,VkSurfaceKHR surface=VK_NULL_HANDLE,
                                 VkPhysicalDevice prefer=VK_NULL_HANDLE);

class VulkanDevice {
public:
    VulkanDevice(std::shared_ptr<VulkanInstance>,VulkanAdapter,
                 std::span<const char* const> extensions,const void* featureChain);
    ~VulkanDevice();
    VulkanDevice(const VulkanDevice&)=delete;
    VulkanDevice& operator=(const VulkanDevice&)=delete;
    VkDevice vk() const {return device_;}
    uint32_t universalQueues() const {return universalQueues_;}
private:
    uint32_t universalQueues_=1;
    std::shared_ptr<VulkanInstance> instance_;
    VkDevice device_=VK_NULL_HANDLE;
};

class VulkanSwapchain {
public:
    VulkanSwapchain(VkDevice,VulkanAdapter,std::shared_ptr<VulkanSurface>,VkExtent2D requested,
                    VkSurfaceFormatKHR preferred={VK_FORMAT_B8G8R8A8_SRGB,VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},
                    VkSwapchainKHR old=VK_NULL_HANDLE);
    ~VulkanSwapchain();
    VulkanSwapchain(const VulkanSwapchain&)=delete;
    VulkanSwapchain& operator=(const VulkanSwapchain&)=delete;

    VkSwapchainKHR vk() const {return swapchain_;}
    VkSurfaceFormatKHR format() const {return format_;}
    VkExtent2D extent() const {return extent_;}
    VkImageUsageFlags usage() const {return usage_;}
    uint32_t minImageCount() const {return minImages_;}
    std::span<const VkImage> images() const {return images_;}
    VkSemaphore acquired(uint32_t slot) const {return acquired_.at(slot);}
    VkSemaphore finished(uint32_t image) const {return finished_.at(image);}
    VkResult acquire(uint32_t slot,uint32_t& image) const;
    VkPresentInfoKHR presentInfo(const uint32_t& image) const;
private:
    void release() noexcept;
    VkDevice device_;
    std::shared_ptr<VulkanSurface> surface_;
    VkSwapchainKHR swapchain_=VK_NULL_HANDLE;
    VkSurfaceFormatKHR format_{};
    VkExtent2D extent_{};
    VkImageUsageFlags usage_=0;
    uint32_t minImages_=0;
    std::vector<VkImage> images_;
    std::vector<VkSemaphore> acquired_,finished_;
};

}
