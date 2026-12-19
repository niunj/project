#pragma once
#include "SensorAllocation.h"
#include <cstdio>
#include <rocky_env/SensorRecorderBridge.h>
#include <vsg/state/Buffer.h>
#include <vsg/state/ImageView.h>

namespace rockyenv::sensor {
// Borrow handles solely for the remaining graph descriptors and barriers.
// A graph can retain either an image or its view independently.
class StorageBinding final : public vsg::Inherit<vsg::Buffer,StorageBinding> {
public:
    StorageBinding(vsg::Device* host,SensorDevicePtr owner,VkDeviceSize bytes,bool mapped)
        :Inherit(bytes,SensorAllocation::storageUsage,VK_SHARING_MODE_EXCLUSIVE),storage_(std::move(owner)) {
        storage_.storage(bytes,mapped);
        auto& record=_vulkanData[host->deviceID];
        record.device=host;
        record.buffer=storage_.buffer();
    }
    ~StorageBinding() override {for(auto& record:_vulkanData)record.buffer=VK_NULL_HANDLE;}
    void* mapped() const {return storage_.mapped();}
private:
    SensorAllocation storage_;
};
class TargetBinding final : public vsg::Inherit<vsg::Image,TargetBinding> {
public:
    TargetBinding(vsg::Device* host,VkExtent2D size,VkFormat fmt,VkImageUsageFlags use,VkImageAspectFlags aspect)
        :storage_(SensorRecorderBridge::share(host)) {
        storage_.target(size,fmt,use,aspect);
        imageType=VK_IMAGE_TYPE_2D;
        extent={size.width,size.height,1};
        format=fmt;
        usage=use;
        mipLevels=arrayLayers=1;
        samples=VK_SAMPLE_COUNT_1_BIT;
        tiling=VK_IMAGE_TILING_OPTIMAL;
        initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        auto& record=_vulkanData[host->deviceID];
        record.device=host;
        record.image=storage_.image();
    }
    ~TargetBinding() override {for(auto& record:_vulkanData)record.image=VK_NULL_HANDLE;}
    VkImageView view() const {return storage_.view();}
private:
    SensorAllocation storage_;
};
class ViewBinding final : public vsg::Inherit<vsg::ImageView,ViewBinding> {
public:
    ViewBinding(vsg::Device* host,VkExtent2D size,VkFormat fmt,VkImageUsageFlags use,VkImageAspectFlags aspect)
        :Inherit(TargetBinding::create(host,size,fmt,use,aspect),aspect) {
        auto& record=_vulkanData[host->deviceID];
        record.device=host;
        record.imageView=static_cast<TargetBinding*>(image.get())->view();
    }
    ~ViewBinding() override {for(auto& record:_vulkanData)record.imageView=VK_NULL_HANDLE;}
};
inline vsg::ref_ptr<vsg::ImageView> sensorTarget(vsg::Device* host,uint32_t w,uint32_t h,VkImageUsageFlags usage,
        VkFormat fmt=VK_FORMAT_R32G32B32A32_SFLOAT,VkImageAspectFlags aspect=VK_IMAGE_ASPECT_COLOR_BIT) {
    return ViewBinding::create(host,VkExtent2D{w,h},fmt,usage,aspect);
}
inline bool diagnosticRead(vsg::Device& host,const std::vector<GpuContext::Readback>& requests) {
    try {
        GpuContext context;
        context.initialize(false,SensorRecorderBridge::share(&host));
        context.readbackBatch(requests);
        return true;
    } catch(const std::exception& e) {
        std::fprintf(stderr,"[sensor] readback failed: %s\n",e.what());
        return false;
    }
}
}
