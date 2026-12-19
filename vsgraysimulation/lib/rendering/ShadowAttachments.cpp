#include "ShadowAttachments.h"
#include <vsgraysim/render/VulkanSceneRenderer.h>
#include <vsg/all.h>
#include <algorithm>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace vsgraysim::render {
namespace {
class ShadowLedger : public vsg::Inherit<vsg::Object,ShadowLedger> {
public:
    std::mutex mutex;
    ShadowAttachmentUsage usage;
};

vsg::ref_ptr<ShadowLedger> ledger(vsg::Device& device) {
    static std::mutex mutex;
    const std::scoped_lock lock(mutex);
    constexpr auto key="vsgraysim.shadowAttachmentUsage";
    auto result=device.getRefObject(key).cast<ShadowLedger>();
    if(!result) {
        result=ShadowLedger::create();
        device.setObject(key,result);
    }
    return result;
}

// The dedicated allocation holds this token until its Vulkan storage is freed.
class ShadowAllocation : public vsg::Inherit<vsg::Object,ShadowAllocation> {
public:
    ShadowAllocation(vsg::ref_ptr<ShadowLedger> ledger,uint64_t bytes)
        :ledger_(std::move(ledger)),bytes_(bytes) {
        const std::scoped_lock lock(ledger_->mutex);
        auto& usage=ledger_->usage;
        usage.liveBytes+=bytes_;
        usage.peakBytes=std::max(usage.peakBytes,usage.liveBytes);
        ++usage.allocatedAtlases;
        ++usage.liveAtlases;
    }
    ~ShadowAllocation() override {
        const std::scoped_lock lock(ledger_->mutex);
        auto& usage=ledger_->usage;
        usage.liveBytes-=bytes_;
        --usage.liveAtlases;
        ++usage.releasedAtlases;
    }
private:
    vsg::ref_ptr<ShadowLedger> ledger_;
    uint64_t bytes_;
};

class ShadowBarrier : public vsg::Inherit<vsg::Command,ShadowBarrier> {
public:
    explicit ShadowBarrier(ImageBarrierBatch batch):batch_(std::move(batch)) {}
    void record(vsg::CommandBuffer& command) const override { batch_.record(command); }
private:
    ImageBarrierBatch batch_;
};
}

ShadowAttachmentUsage shadowAttachmentUsage(vsg::Device& device) {
    auto stats=ledger(device);
    const std::scoped_lock lock(stats->mutex);
    return stats->usage;
}

ShadowAttachments::ShadowAttachments(vsg::Image& atlas,vsg::Device& device):atlas_(&atlas) {
    const auto id=device.deviceID;
    if(atlas.getDeviceMemory(id))throw std::logic_error("shadow atlas was bound before attachment preparation");
    if(auto result=atlas.compile(&device);result!=VK_SUCCESS)
        throw vsg::Exception{"create shadow atlas",result};
    const auto bytes=atlas.getMemoryRequirements(id).size;
    // Dedicated memory returns to Vulkan with the atlas. It cannot remain as
    // idle capacity in a VSG pool shared by the other viewports.
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image=atlas.vk(id);
    if(auto result=atlas.allocateAndBindMemory(&device,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,&dedicated);result!=VK_SUCCESS)
        throw vsg::Exception{"bind shadow atlas memory",result};
    atlas.getDeviceMemory(id)->setObject("vsgraysim.shadowAllocation",ShadowAllocation::create(ledger(device),bytes));
}

void ShadowAttachments::bind(vsg::ViewDependentState& lighting,vsg::Context& context) {
    auto plan=compileShadowImagePlan(atlas_->vk(context.deviceID),atlas_->arrayLayers);
    auto& entries=lighting.preRenderSwitch->children;
    if(entries.size()!=plan.layers.size())throw std::logic_error("shadow layers do not match view render passes");
    initialize_=std::move(plan.initialize);
    for(size_t i=0;i<entries.size();++i) {
        auto group=vsg::Group::create();
        group->addChild(ShadowBarrier::create(std::move(plan.layers[i].beforeDraw)));
        group->addChild(entries[i].node);
        group->addChild(ShadowBarrier::create(std::move(plan.layers[i].afterDraw)));
        entries[i].node=std::move(group);
    }
}

void ShadowAttachments::initialize(vsg::CommandBuffer& command) const {
    if(!lastUse)initialize_.record(command);
}

void ShadowAttachments::unbind(vsg::ViewDependentState& lighting) const {
    // Compiled VSG contexts can retain a view after its host closes. Detach
    // the framebuffer and sampled views once the closing view's draws retire.
    lighting.preRenderSwitch->children.clear();
    for(const auto& layer:lighting.shadowMaps)layer.renderGraph->framebuffer.reset();
    for(const auto& descriptor:lighting.descriptorSet->descriptors) {
        if(const auto image=descriptor.cast<vsg::DescriptorImage>()) {
            for(const auto& info:image->imageInfoList) {
                if(info->imageView&&info->imageView->image==atlas_)info->imageView.reset();
            }
        }
    }
    lighting.shadowDepthImage.reset();
}
}
