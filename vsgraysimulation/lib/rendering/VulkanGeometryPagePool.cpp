#include <vsgraysim/render/VulkanGeometryPagePool.h>
#include <vsgraysim/render/DevicePageBudget.h>

#include <vsg/core/observer_ptr.h>
#include <vsg/vk/Device.h>
#include <vsg/vk/DeviceMemory.h>
#include <vsg/vk/Fence.h>
#include <vsg/vk/Queue.h>
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string_view>

namespace vsgraysim::render {
namespace {

constexpr VkDeviceSize slabSize=8*1024*1024;
constexpr VkDeviceSize alignment=16;
constexpr VkBufferUsageFlags geometryUsage=VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|
    VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;

VkDeviceSize align(VkDeviceSize bytes) {
    return (bytes+alignment-1)&~(alignment-1);
}

void check(VkResult result,const char* operation) {
    if(result!=VK_SUCCESS)throw vsg::Exception{operation,result};
}

struct Statistics {
    std::atomic<uint64_t> allocated=0,released=0,liveBytes=0;
};

struct PageKey {
    GeometryPageAddress address;
    uint64_t contentVersion;
    auto operator<=>(const PageKey&) const = default;
};

struct PageData {
    std::vector<vsg::ref_ptr<vsg::Data>> arrays;
    std::vector<VkDeviceSize> offsets;
    VkDeviceSize bytes=0;
    uint64_t version=14695981039346656037ull;

    void add(vsg::Data& data) {
        offsets.push_back(bytes);
        arrays.emplace_back(&data);
        const auto size=data.dataSize();
        bytes+=align(size);
        version=(version^size)*1099511628211ull;
        // Fingerprint is a lookup accelerator. Sharing also checks the bytes.
        const auto* p=static_cast<const unsigned char*>(data.dataPointer());
        for(size_t i=0;i<size;++i)version=(version^p[i])*1099511628211ull;
    }

    bool equals(const PageData& other) const {
        return arrays.size()==other.arrays.size()&&std::equal(arrays.begin(),arrays.end(),other.arrays.begin(),
            [](const auto& a,const auto& b) {
                return a==b||(a->dataSize()==b->dataSize()&&
                    std::memcmp(a->dataPointer(),b->dataPointer(),a->dataSize())==0);
            });
    }
};

class GeometryPage : public vsg::Inherit<vsg::BufferInfo,GeometryPage> {
public:
    GeometryPage(vsg::BufferInfo& slice,PageKey key,PageData data,std::shared_ptr<Statistics> statistics)
        :key(std::move(key)),data(std::move(data)),statistics_(std::move(statistics)) {
        take(slice);
        statistics_->liveBytes+=range;
        ++statistics_->allocated;
    }
    const PageKey key;
    const PageData data;
private:
    ~GeometryPage() override {
        const auto bytes=range;
        release();
        statistics_->liveBytes-=bytes;
        ++statistics_->released;
    }
    std::shared_ptr<Statistics> statistics_;
};

// The buffer wrapper exposes native ranges to the existing VSG draw adapter.
// Keep allocation of these slabs out of VSG's automatic geometry staging pool.
vsg::ref_ptr<vsg::Buffer> newSlab(vsg::Device& device,VkDeviceSize bytes,VkBufferUsageFlags usage,
                                 VkMemoryPropertyFlags properties) {
    auto buffer=vsg::Buffer::create(bytes,usage,VK_SHARING_MODE_EXCLUSIVE);
    buffer->compile(&device);
    const auto requirements=buffer->getMemoryRequirements(device.deviceID);
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.buffer=buffer->vk(device.deviceID);
    auto memory=vsg::DeviceMemory::create(&device,requirements,properties,&dedicated);
    if(!memory->reserve(bytes,requirements.alignment).first)throw std::logic_error("allocate Vulkan geometry slab");
    check(buffer->bind(memory,0),"bind Vulkan geometry slab");
    return buffer;
}

using Slabs=std::vector<vsg::ref_ptr<vsg::Buffer>>;

vsg::ref_ptr<vsg::BufferInfo> reserve(Slabs& slabs,vsg::Device& device,VkDeviceSize bytes,
    VkBufferUsageFlags usage,VkMemoryPropertyFlags properties,DevicePageBudget* budget=nullptr,bool exact=false) {
    for(const auto& slab:slabs) {
        if(const auto [ok,offset]=slab->reserve(bytes,alignment);ok)
            return vsg::BufferInfo::create(slab,offset,bytes);
    }
    auto slab=newSlab(device,exact?bytes:std::max(slabSize,bytes),usage,properties);
    if(budget) {
        const auto actual=slab->getMemoryRequirements(device.deviceID).size;
        auto charge=budget->reserveResident(DevicePageKind::TargetGeometry,actual);
        if(!charge)throw std::runtime_error("geometry slab could not enter the device budget");
        slab->setObject("vsgraysim.residentGeometry",charge);
    }
    slabs.push_back(slab);
    const auto [ok,offset]=slab->reserve(bytes,alignment);
    if(!ok)throw std::logic_error("reserve Vulkan geometry slab range");
    return vsg::BufferInfo::create(slab,offset,bytes);
}

uint64_t slabBytes(const Slabs& slabs) {
    uint64_t bytes=0;
    for(const auto& slab:slabs)bytes+=slab->size;
    return bytes;
}

bool unoccupied(const vsg::ref_ptr<vsg::Buffer>& slab) {return slab->totalReservedSize()==0;}

struct Patch {
    vsg::ref_ptr<GeometryPage> page;
    vsg::ref_ptr<vsg::BufferInfo> staging;
};

struct UploadFlight {
    VkCommandBuffer commands=VK_NULL_HANDLE;
    vsg::ref_ptr<vsg::Fence> finished;
    std::vector<Patch> patches;
};

}

struct VulkanGeometryPagePool::State {
    State(vsg::Device& device,vsg::Queue& queue):device(&device),queue(&queue),budget(device) {
        VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        info.flags=VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        info.queueFamilyIndex=queue.queueFamilyIndex();
        check(vkCreateCommandPool(device,&info,device.getAllocationCallbacks(),&commands),
              "create geometry upload command pool");
    }
    ~State() {
        for(const auto& flight:flights)flight.finished->wait(UINT64_MAX);
        vkDestroyCommandPool(*device,commands,device->getAllocationCallbacks());
    }
    void collect() {
        while(!flights.empty()) {
            const auto result=flights.front().finished->status();
            if(result==VK_NOT_READY)break;
            check(result,"query geometry upload fence");
            vkFreeCommandBuffers(*device,commands,1,&flights.front().commands);
            flights.pop_front();
        }
        const auto released=statistics->released.load();
        if(released!=lastTrimReleased) {
            lastTrimReleased=released;
            std::erase_if(pages,[](const auto& page){return !page.second.valid();});
            std::erase_if(geometry,unoccupied);
            std::erase_if(detail,unoccupied);
            // Keep staging capacity warm while views retain device geometry.
            if(geometry.empty()&&detail.empty())std::erase_if(staging,unoccupied);
        }
    }

    const vsg::ref_ptr<vsg::Device> device;
    const vsg::ref_ptr<vsg::Queue> queue;
    DevicePageBudget budget;
    VkCommandPool commands=VK_NULL_HANDLE;
    mutable std::mutex lock;
    Slabs geometry,detail,staging;
    std::multimap<PageKey,vsg::observer_ptr<GeometryPage>> pages;
    std::deque<UploadFlight> flights;
    std::shared_ptr<Statistics> statistics=std::make_shared<Statistics>();
    uint64_t hits=0,uploaded=0,submissions=0;
    uint64_t lastTrimReleased=0;
};

bool useNativeGeometryPages() {
    const auto* setting=std::getenv("VSGRAYSIM_NATIVE_GEOMETRY_PAGES");
    return !setting||std::string_view(setting)=="1";
}

VulkanGeometryPagePool::VulkanGeometryPagePool(vsg::Device& device,vsg::Queue& queue)
    :state_(std::make_unique<State>(device,queue)) {}
VulkanGeometryPagePool::~VulkanGeometryPagePool()=default;

std::shared_ptr<VulkanGeometryPagePool> VulkanGeometryPagePool::get(vsg::Device& device,vsg::Queue& queue) {
    static std::mutex lock;
    static std::map<std::pair<VkDevice,VkQueue>,std::weak_ptr<VulkanGeometryPagePool>> devices;
    std::lock_guard guard(lock);
    std::erase_if(devices,[](const auto& device){return device.second.expired();});
    auto& entry=devices[{device.vk(),queue.vk()}];
    if(auto pool=entry.lock())return pool;
    auto pool=std::shared_ptr<VulkanGeometryPagePool>(new VulkanGeometryPagePool(device,queue));
    entry=pool;
    return pool;
}

bool VulkanGeometryPagePool::belongsTo(const vsg::VertexIndexDraw& draw,const GeometryPageAddress& address) {
    auto* page=draw.indices?dynamic_cast<const GeometryPage*>(draw.indices->parent.get()):nullptr;
    return page&&page->key.address==address;
}

GeometryPageUpload VulkanGeometryPagePool::upload(std::span<const GeometryPageInput> inputs) {
    auto& s=*state_;
    std::lock_guard guard(s.lock);
    s.collect();
    GeometryPageUpload result;
    struct PreparedDraw {
        vsg::VertexIndexDraw* draw;
        vsg::BufferInfoList vertices;
        vsg::ref_ptr<vsg::BufferInfo> indices;
    };
    std::vector<PreparedDraw> prepared;
    UploadFlight upload;
    std::multimap<PageKey,vsg::observer_ptr<GeometryPage>> pending;
    const auto id=s.device->deviceID;
    const auto findOrStage=[&](GeometryPageAddress address,PageData data) {
        const auto kind=address.kind;
        const PageKey key{std::move(address),data.version};
        vsg::ref_ptr<GeometryPage> page;
        for(const auto* map:{&s.pages,&pending}) {
            const auto [first,last]=map->equal_range(key);
            for(auto found=first;found!=last;++found) {
                auto resident=found->second.ref_ptr();
                if(resident&&resident->data.equals(data)) {page=std::move(resident);break;}
            }
            if(page)break;
        }
        if(page)++result.sharedPages;
        else {
            const bool detail=kind==GeometryPageKind::TargetStream;
            // Streamed detail has already reserved its dedicated footprint.
            auto slice=reserve(detail?s.detail:s.geometry,*s.device,data.bytes,geometryUsage,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,detail?nullptr:&s.budget,detail);
            page=GeometryPage::create(*slice,key,std::move(data),s.statistics);
            auto staging=reserve(s.staging,*s.device,page->range,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            const auto& buffer=staging->buffer;
            auto* memory=buffer->getDeviceMemory(id);
            void* mapped=nullptr;
            check(memory->map(buffer->getMemoryOffset(id)+staging->offset,staging->range,0,&mapped),
                  "map geometry upload staging slab");
            std::memset(mapped,0,staging->range);
            for(size_t i=0;i<page->data.arrays.size();++i) {
                const auto& source=page->data.arrays[i];
                std::memcpy(static_cast<char*>(mapped)+page->data.offsets[i],source->dataPointer(),source->dataSize());
            }
            memory->unmap();
            upload.patches.push_back({page,std::move(staging)});
            pending.emplace(key,vsg::observer_ptr<GeometryPage>(page));
            if(kind==GeometryPageKind::TargetTint)result.materialBytes+=page->range;
            else {
                result.bytes+=page->range;
                if(kind==GeometryPageKind::Terrain||kind==GeometryPageKind::TerrainStream)
                    ++result.terrainPages;
                else ++result.targetPages;
            }
        }
        return page;
    };
    for(const auto& input:inputs) {
        auto& draw=*input.draw;
        if(belongsTo(draw,input.address))continue;
        if(!draw.indices||!draw.indices->data||draw.arrays.empty()||
           std::any_of(draw.arrays.begin(),draw.arrays.end(),[](const auto& info) {
               return !info||!info->data||info->data->dynamic()||!info->data->dataSize();
           })||draw.indices->data->dynamic()||!draw.indices->data->dataSize())continue;
        // The fourth target attribute is a single per-instance colour.
        const bool separateTint=input.address.kind==GeometryPageKind::Target&&draw.arrays.size()==4&&
                                 draw.arrays[3]->data->dataSize()==sizeof(vsg::vec4);
        const auto attributes=draw.arrays.size()-size_t(separateTint);
        PageData data;
        for(size_t i=0;i<attributes;++i)data.add(*draw.arrays[i]->data);
        data.add(*draw.indices->data);
        auto page=findOrStage(input.address,std::move(data));
        auto binding=[&](const vsg::ref_ptr<GeometryPage>& page,vsg::Data& source,size_t i) {
            auto info=vsg::BufferInfo::create(page->buffer,page->offset+page->data.offsets[i],
                                              source.dataSize(),&source);
            info->parent=page;
            info->syncModifiedCounts(id);
            return info;
        };
        auto& entry=prepared.emplace_back();
        entry.draw=&draw;
        for(size_t i=0;i<attributes;++i)entry.vertices.push_back(binding(page,*draw.arrays[i]->data,i));
        if(separateTint) {
            PageData tint;
            tint.add(*draw.arrays[3]->data);
            auto address=input.address;
            address.kind=GeometryPageKind::TargetTint;
            entry.vertices.push_back(binding(findOrStage(std::move(address),std::move(tint)),*draw.arrays[3]->data,0));
        }
        entry.indices=binding(page,*draw.indices->data,attributes);
    }
    if(!upload.patches.empty()) {
        upload.finished=vsg::Fence::create(s.device.get());
        // Insert first so a submission always has an owner, even on allocation failure.
        s.flights.push_back(std::move(upload));
        auto& flight=s.flights.back();
        try {
            VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            allocation.commandPool=s.commands;
            allocation.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocation.commandBufferCount=1;
            check(vkAllocateCommandBuffers(*s.device,&allocation,&flight.commands),"allocate geometry upload commands");
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            check(vkBeginCommandBuffer(flight.commands,&begin),"begin geometry upload commands");
            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask=VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_INDEX_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            vkCmdPipelineBarrier(flight.commands,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT|VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT,0,1,&barrier,0,nullptr,0,nullptr);
            for(const auto& patch:flight.patches) {
                const VkBufferCopy copy{patch.staging->offset,patch.page->offset,patch.page->range};
                vkCmdCopyBuffer(flight.commands,patch.staging->buffer->vk(id),patch.page->buffer->vk(id),1,&copy);
            }
            barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask=VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_INDEX_READ_BIT;
            vkCmdPipelineBarrier(flight.commands,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                0,1,&barrier,0,nullptr,0,nullptr);
            check(vkEndCommandBuffer(flight.commands),"end geometry upload commands");
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount=1;
            submit.pCommandBuffers=&flight.commands;
            check(s.queue->submit(submit,flight.finished),"submit native geometry pages");
        } catch(...) {
            if(flight.commands)vkFreeCommandBuffers(*s.device,s.commands,1,&flight.commands);
            s.flights.pop_back();
            throw;
        }
        s.pages.merge(pending);
        ++s.submissions;
        s.uploaded+=result.bytes+result.materialBytes;
    }
    for(auto& entry:prepared) {
        entry.draw->arrays=std::move(entry.vertices);
        entry.draw->indices=std::move(entry.indices);
    }
    s.hits+=result.sharedPages;
    return result;
}

void VulkanGeometryPagePool::collect() {
    std::lock_guard guard(state_->lock);
    state_->collect();
}

GeometryPageUsage VulkanGeometryPagePool::usage() const {
    const auto& s=*state_;
    std::lock_guard guard(s.lock);
    const uint64_t released=s.statistics->released.load(), allocated=s.statistics->allocated.load();
    return {allocated-released,s.statistics->liveBytes.load(),slabBytes(s.geometry)+slabBytes(s.detail),slabBytes(s.staging),
        allocated,released,s.hits,s.uploaded,s.submissions,s.flights.size()};
}

}
