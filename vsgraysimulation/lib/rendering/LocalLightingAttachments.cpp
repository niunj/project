#include <vsgraysim/render/LocalLightingAttachments.h>
#include <vsgraysim/render/FrameImagePlan.h>
#include <vsg/all.h>
#include <algorithm>
#include <mutex>
#include <stdexcept>

namespace vsgraysim::render {
namespace {
class Ledger : public vsg::Inherit<vsg::Object,Ledger> {
public:
    std::mutex mutex;
    LightingAttachmentUsage usage;
};

vsg::ref_ptr<Ledger> lightingLedger(vsg::Device& device) {
    static std::mutex mutex;
    const std::scoped_lock lock(mutex);
    constexpr auto key="vsgraysim.localLightingAttachments";
    auto entry=device.getRefObject(key).cast<Ledger>();
    if(!entry) {
        entry=Ledger::create();
        device.setObject(key,entry);
    }
    return entry;
}

class Allocation : public vsg::Inherit<vsg::Object,Allocation> {
public:
    Allocation(vsg::ref_ptr<Ledger> ledger,uint64_t size):ledger_(std::move(ledger)),size_(size) {
        const std::scoped_lock lock(ledger_->mutex);
        auto& usage=ledger_->usage;
        usage.liveBytes+=size_;
        usage.peakBytes=std::max(usage.peakBytes,usage.liveBytes);
        ++usage.allocatedImages;
    }
    ~Allocation() override {
        const std::scoped_lock lock(ledger_->mutex);
        ledger_->usage.liveBytes-=size_;
        ++ledger_->usage.releasedImages;
    }
private:
    vsg::ref_ptr<Ledger> ledger_;
    uint64_t size_;
};

struct WorkPlan {
    LightingImagePlan images;
    std::vector<LightingImageBinding> bindings;
    vsg::ImageInfoList published, scratch;
    bool recorded=false;
};

enum class Stage { BeforeCompute, BeforeFilter, Publish };

class WorkBarrier : public vsg::Inherit<vsg::Command,WorkBarrier> {
public:
    WorkBarrier(std::shared_ptr<WorkPlan> work,Stage stage):work_(std::move(work)),stage_(stage) {}
    void record(vsg::CommandBuffer& command) const override {
        const auto& images=work_->images;
        switch(stage_) {
            case Stage::BeforeCompute:
                (work_->recorded?images.reuseCompute:images.firstCompute).record(command);
                break;
            case Stage::BeforeFilter:
                images.beforeFilter.record(command);
                break;
            case Stage::Publish:
                images.publish(command,work_->bindings);
                work_->recorded=true;
                break;
        }
    }
private:
    std::shared_ptr<WorkPlan> work_;
    Stage stage_;
};

vsg::ref_ptr<vsg::ImageView> scratchImage(vsg::Device& device,const vsg::ImageInfo& published) {
    const auto& base=*published.imageView->image;
    auto image=vsg::Image::create();
    image->imageType=base.imageType;
    image->format=base.format;
    image->extent=base.extent;
    image->arrayLayers=base.arrayLayers;
    image->mipLevels=1;
    image->usage=VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if(const auto result=image->compile(&device);result!=VK_SUCCESS)throw vsg::Exception{"create lighting scratch",result};
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image=image->vk(device.deviceID);
    if(const auto result=image->allocateAndBindMemory(&device,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,&dedicated);
        result!=VK_SUCCESS)throw vsg::Exception{"allocate lighting scratch",result};
    image->getDeviceMemory(device.deviceID)->setObject("vsgraysim.lightingAllocation",
        Allocation::create(lightingLedger(device),image->getMemoryRequirements(device.deviceID).size));
    auto view=vsg::ImageView::create(image,VK_IMAGE_ASPECT_COLOR_BIT);
    view->viewType=published.imageView->viewType;
    view->subresourceRange.layerCount=base.arrayLayers;
    view->compile(&device);
    return view;
}
}

LightingAttachmentUsage localLightingAttachmentUsage(vsg::Device& device) {
    auto ledger=lightingLedger(device);
    const std::scoped_lock lock(ledger->mutex);
    return ledger->usage;
}

void LocalLightingAttachments::dispatch(vsg::Switch& target,uint64_t revision,const vsg::ImageInfoList& published,
                                       const Encode& encode) {
    if(!work_||revision_!=revision) {
        auto plan=std::make_shared<WorkPlan>();
        plan->published=published;
        for(const auto& image:published) {
            auto view=scratchImage(context_.device,*image);
            const auto id=context_.device.deviceID;
            plan->bindings.push_back({view->image->vk(id),image->imageView->image->vk(id),
                view->image->extent,view->image->arrayLayers});
            plan->scratch.push_back(vsg::ImageInfo::create(image->sampler,view,VK_IMAGE_LAYOUT_GENERAL));
        }
        const bool filter=published.size()==2;
        plan->images=compileLightingImagePlan(plan->bindings,filter);
        auto next=vsg::Group::create();
        next->addChild(WorkBarrier::create(plan,Stage::BeforeCompute));
        next->addChild(encode(plan->scratch,filter?WorkBarrier::create(plan,Stage::BeforeFilter):nullptr));
        next->addChild(WorkBarrier::create(plan,Stage::Publish));
        const auto compiled=context_.viewer.compileManager->compile(next,[view=context_.view](vsg::Context& context) {
            return context.view==view;
        });
        if(!compiled)throw vsg::Exception{"compile local lighting attachments: "+compiled.message,compiled.result};
        context_.viewer.publish(compiled);
        reset(target);
        work_=std::move(next);
        revision_=revision;
        target.addChild(true,work_);
    }
    target.setAllChildren(true);
}

void LocalLightingAttachments::reset(vsg::Switch& target) {
    target.children.clear();
    if(work_)context_.retire(std::move(work_),revision_);
    revision_=0;
}
}
