#include <vsgraysim/render/VulkanTexturePagePool.h>

#include <vsg/all.h>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <string_view>

namespace vsgraysim::render {
namespace {

struct Key {
    TexturePageAddress address;
    VkFormat format;
    uint32_t width,height,mips;
    uint64_t version;
    auto operator<=>(const Key&) const = default;
};

uint64_t version(const vsg::Data& data) {
    uint64_t value=14695981039346656037ull;
    const auto* source=static_cast<const uint8_t*>(data.dataPointer());
    for(size_t length=data.dataSize();length>=8;length-=8,source+=8) {
        uint64_t word;
        std::memcpy(&word,source,8);
        value=(value^word)*1099511628211ull;
    }
    for(size_t i=0;i<data.dataSize()%8;++i)value=(value^source[i])*1099511628211ull;
    return value;
}

struct Counters {
    std::atomic<uint64_t> allocations=0,releases=0,liveBytes=0,uploadedBytes=0,reuses=0;
    std::array<std::atomic<uint64_t>,size_t(TexturePageChannel::Count)> channelUploads{};
};

// VSG records the copy and generates the original hardware-filtered mip chain.
// Only this command can upload the page; descriptor compilation sees a GPU image.
class UploadTextures : public vsg::Inherit<vsg::Compilable,UploadTextures> {
public:
    vsg::ImageInfoList images;
    void compile(vsg::Context& context) override {
        if(submitted)return;
        for(const auto& info:images) {
            auto& image=*info->imageView->image;
            context.copy(image.data,info,image.mipLevels);
        }
        submitted=true;
    }
    bool submitted=false;
};
}

struct VulkanTexturePagePool::Page {
    Key key;
    vsg::ref_ptr<vsg::Data> data;
    vsg::ref_ptr<vsg::Sampler> sampler;
    vsg::ref_ptr<vsg::ImageInfo> prepared;
    vsg::observer_ptr<vsg::Image> resident;
    uint64_t bytes=0,sharedKey=0;
};

namespace {
class TextureAllocation : public vsg::Inherit<vsg::Object,TextureAllocation> {
public:
    TextureAllocation(VulkanTexturePagePool::Ticket ticket,vsg::ref_ptr<vsg::Object> budget,
                      std::shared_ptr<Counters> counters)
        :ticket(std::move(ticket)),budget_(std::move(budget)),counters_(std::move(counters)) {
        counters_->liveBytes+=this->ticket->bytes;
        ++counters_->allocations;
    }
    const VulkanTexturePagePool::Ticket ticket;
private:
    ~TextureAllocation() override {
        counters_->liveBytes-=ticket->bytes;
        ++counters_->releases;
    }
    vsg::ref_ptr<vsg::Object> budget_;
    std::shared_ptr<Counters> counters_;
};

vsg::ref_ptr<vsg::ImageInfo> prepare(vsg::Device& device,vsg::Sampler& sampler,vsg::Data& data) {
    auto info=vsg::ImageInfo::create(vsg::ref_ptr<vsg::Sampler>(&sampler),vsg::ref_ptr<vsg::Data>(&data));
    info->computeNumMipMapLevels();
    auto& image=*info->imageView->image;
    if(image.compile(&device)!=VK_SUCCESS)throw std::runtime_error("texture page image creation failed");
    return info;
}
}

struct VulkanTexturePagePool::State {
    explicit State(vsg::Device& device):device(&device),budget(device) {}
    vsg::ref_ptr<vsg::Device> device;
    DevicePageBudget budget;
    std::mutex lock;
    std::multimap<Key,std::weak_ptr<Page>> pages;
    std::shared_ptr<Counters> counters=std::make_shared<Counters>();
};

bool useNativeTexturePages() {
    const auto* setting=std::getenv("VSGRAYSIM_NATIVE_TEXTURE_PAGES");
    return !setting||std::string_view(setting)=="1";
}

VulkanTexturePagePool::VulkanTexturePagePool(vsg::Device& device):state_(std::make_unique<State>(device)) {}
VulkanTexturePagePool::~VulkanTexturePagePool()=default;

std::shared_ptr<VulkanTexturePagePool> VulkanTexturePagePool::get(vsg::Device& device) {
    static std::mutex lock;
    static std::map<VkDevice,std::weak_ptr<VulkanTexturePagePool>> devices;
    std::lock_guard guard(lock);
    std::erase_if(devices,[](const auto& item){return item.second.expired();});
    auto& slot=devices[device.vk()];
    if(auto pool=slot.lock())return pool;
    auto pool=std::shared_ptr<VulkanTexturePagePool>(new VulkanTexturePagePool(device));
    slot=pool;
    return pool;
}

VulkanTexturePagePool::Ticket VulkanTexturePagePool::identify(TexturePageAddress address,const vsg::ImageInfo& info) {
    if(!info.imageView||!info.imageView->image)return {};
    auto data=info.imageView->image->data;
    if(!info.sampler||!data||data->dynamic()||!data->dataSize())return {};
    const Key key{std::move(address),data->properties.format,data->width(),data->height(),
                  vsg::computeNumMipMapLevels(data,info.sampler),version(*data)};
    auto& s=*state_;
    std::lock_guard guard(s.lock);
    std::erase_if(s.pages,[](const auto& item){return item.second.expired();});
    const auto [first,last]=s.pages.equal_range(key);
    for(auto it=first;it!=last;++it)if(auto page=it->second.lock()) {
        if(page->data==data||(page->data->dataSize()==data->dataSize()&&
            std::memcmp(page->data->dataPointer(),data->dataPointer(),data->dataSize())==0))return page;
    }
    auto page=std::make_shared<Page>();
    page->key=key;
    page->data=data;
    page->sampler=info.sampler;
    page->prepared=prepare(*s.device,*info.sampler,*data);
    page->bytes=page->prepared->imageView->image->getMemoryRequirements(s.device->deviceID).size;
    page->sharedKey=s.budget.newSharedKey();
    s.pages.emplace(key,page);
    return page;
}

DevicePageRequest VulkanTexturePagePool::demand(const Ticket& page,uint64_t viewKey,double coverage) const {
    return {viewKey,page->bytes,coverage,page->key.address.kind,false,page->sharedKey};
}

vsg::ref_ptr<vsg::ImageInfo> VulkanTexturePagePool::acquire(const Ticket& page,SceneFrameExecutor& viewer,
        DevicePageBudget* viewport,const DevicePageRequest* selection) {
    const Request request{page,selection};
    auto images=acquireGroup(std::span(&request,1),viewer,viewport);
    return images.empty()?nullptr:std::move(images.front());
}

std::vector<vsg::ref_ptr<vsg::ImageInfo>> VulkanTexturePagePool::acquireGroup(
    std::span<const Request> requests,SceneFrameExecutor& viewer,DevicePageBudget* viewport) {
    auto& s=*state_;
    std::lock_guard guard(s.lock);
    vsg::ImageInfoList images(requests.size());
    std::vector<size_t> missing;
    std::vector<DevicePageRequest> reservations;
    for(size_t i=0;i<requests.size();++i) {
        const auto& [page,selection]=requests[i];
        if(!page||(viewport&&(!selection||!selection->selected||selection->sharedKey!=page->sharedKey)))return {};
        if(auto image=page->resident.ref_ptr()) {
            images[i]=vsg::ImageInfo::create(page->sampler,vsg::ImageView::create(image),VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        } else {
            missing.push_back(i);
            if(viewport)reservations.push_back(*selection);
        }
    }
    if(missing.empty()) {
        s.counters->reuses+=images.size();
        return images;
    }
    auto charges=viewport?viewport->reserveGroup(reservations):std::vector<vsg::ref_ptr<vsg::Object>>{};
    if(!viewport)for(const auto i:missing) {
        const auto& page=requests[i].page;
        auto charge=s.budget.reserveResident(page->key.address.kind,page->bytes);
        if(!charge)return {};
        charges.push_back(std::move(charge));
    }
    if(charges.size()!=missing.size())return {};
    auto upload=UploadTextures::create();
    for(const auto i:missing) {
        const auto& page=requests[i].page;
        auto info=std::move(page->prepared);
        if(!info)info=prepare(*s.device,*page->sampler,*page->data);
        auto& image=*info->imageView->image;
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.image=image.vk(s.device->deviceID);
        if(image.allocateAndBindMemory(s.device,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,&dedicated)!=VK_SUCCESS)
            throw std::runtime_error("texture page memory bind failed");
        upload->images.push_back(info);
        images[i]=std::move(info);
    }
    if(viewer.compileManager) {
        auto result=viewer.compileManager->compile(upload,[&](vsg::Context& context){return context.device==s.device;});
        if(!result||!upload->submitted)throw std::runtime_error("texture page upload failed: "+result.message);
    } else {
        const auto& task=*viewer.recordAndSubmitTasks.front();
        auto context=vsg::Context::create(s.device.get());
        context->graphicsQueue=task.queue;
        context->commandPool=vsg::CommandPool::create(s.device.get(),task.queue->queueFamilyIndex(),
            VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT);
        upload->compile(*context);
        if(!context->record())throw std::runtime_error("texture page upload did not record commands");
        context->waitForCompletion();
    }
    for(size_t j=0;j<missing.size();++j) {
        const auto i=missing[j];
        const auto& page=requests[i].page;
        auto& image=*images[i]->imageView->image;
        image.data=nullptr;
        image.setValue("vsgraysim.pooledTexture",true);
        image.getDeviceMemory(s.device->deviceID)->setObject("vsgraysim.texturePage",
            TextureAllocation::create(page,std::move(charges[j]),s.counters));
        page->resident=&image;
        s.counters->uploadedBytes+=page->data->dataSize();
        s.counters->channelUploads[size_t(page->key.address.channel)]+=page->data->dataSize();
    }
    s.counters->reuses+=images.size()-missing.size();
    return images;
}

TexturePageUsage VulkanTexturePagePool::usage() const {
    const auto& counters=*state_->counters;
    TexturePageUsage usage{counters.allocations,counters.releases,counters.liveBytes,counters.uploadedBytes,counters.reuses};
    for(size_t i=0;i<usage.channelUploads.size();++i)usage.channelUploads[i]=counters.channelUploads[i].load();
    return usage;
}

}
