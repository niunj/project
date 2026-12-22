#pragma once
#include "GpuPageExchange.h"

namespace vsgraysim::render {
// An immutable, one-consumer image. The producer sends its descriptors only
// after submission. The importer acquires queue ownership and samples in place.
class GpuProductImage {
public:
    static bool supported(const VoxelDeviceContext&) noexcept;
    static std::shared_ptr<GpuProductImage> publish(VoxelDeviceContext&,VkImage,VkExtent2D);
    static std::shared_ptr<GpuProductImage> receive(VoxelDeviceContext&,VkExtent2D,
        const GpuPageExchange::Offer&,std::array<int,3>&);
    ~GpuProductImage();
    GpuProductImage(const GpuProductImage&)=delete;
    VkResult poll(){return frame_.wait(0);}
    VkImage image()const{return image_;}
    VkImageView view()const{return view_;}
    const auto& offer()const{return offer_;}
    const auto& descriptors()const{return fds_;}
private:
    GpuProductImage()=default;
    void create(VoxelDeviceContext&,VkExtent2D,std::array<int,3>*);
    void submit(VoxelDeviceContext&,VkExtent2D,VkImage source);
    VkDevice device_{};
    VkImage image_{};
    VkImageView view_{};
    VkDeviceMemory memory_{};
    VkSemaphore ready_{};
    GpuPageExchange::Offer offer_{};
    std::array<int,3> fds_{-1,-1,-1};
    VoxelFrameContext frame_;
};
}
