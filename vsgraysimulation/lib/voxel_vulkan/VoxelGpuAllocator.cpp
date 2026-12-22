#include "VoxelGpuAllocator.h"
#include "GpuCacheLedger.h"
#include <charconv>
#include <cstdlib>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace vsgraysim::render {
namespace {
using Size=VkDeviceSize;
constexpr Size MiB=1024*1024;
struct Block {
    VkDevice device{};
    VkDeviceMemory memory{};
    uint32_t type=0;
    bool image=false,local=false,dedicated=false,addressed=false;
    Size capacity=0;
    void* mapped=nullptr;
    std::map<Size,Size> used;
    ~Block(){
        if(mapped)vkUnmapMemory(device,memory);
        if(memory)vkFreeMemory(device,memory,nullptr);
    }
    Size firstFit(Size bytes,Size alignment) const {
        Size start=0;
        for(auto [offset,length]:used) {
            if(start<=offset&&bytes<=offset-start)return start;
            start=(offset+length+alignment-1)&~(alignment-1);
        }
        return start<=capacity&&bytes<=capacity-start?start:VK_WHOLE_SIZE;
    }
};
struct Registry {
    std::mutex mutex;
    std::map<VkDevice,std::weak_ptr<VoxelGpuAllocator::State>> devices;
};
Registry& registry(){static Registry r;return r;}
}

struct VoxelGpuAllocator::State {
    VkDevice device{};
    VkPhysicalDeviceMemoryProperties memory{};
    Size atom=1,heap=0;
    VkPhysicalDevice budgetDevice=VK_NULL_HANDLE;
    uint32_t localHeap=0;
    Size driverHeadroom=VK_WHOLE_SIZE,sampledReserved=0;
    std::chrono::steady_clock::time_point nextSample{};
    std::mutex mutex;
    Stats counters;
    std::shared_ptr<GpuCacheLedger> ledger;
    void publish() const {
        if(ledger)ledger->publishBytes(counters.localReservedBytes+counters.exportedBytes);
    }
    std::vector<std::shared_ptr<Block>> blocks;
    void release(const std::shared_ptr<Block>& b,Size offset) {
        std::lock_guard lock(mutex);
        counters.liveBytes-=b->used.at(offset);
        --counters.allocations;
        b->used.erase(offset);
        if(!b->used.empty())return;
        counters.reservedBytes-=b->capacity;
        if(b->local){counters.localReservedBytes-=b->capacity;publish();}
        --counters.blocks;
        std::erase(blocks,b);
    }
};

VoxelGpuAllocator::VoxelGpuAllocator(VkPhysicalDevice physical,VkDevice device):state(std::make_shared<State>()) {
    state->device=device;
    vkGetPhysicalDeviceMemoryProperties(physical,&state->memory);
    VkPhysicalDeviceProperties p{};
    vkGetPhysicalDeviceProperties(physical,&p);
    state->atom=p.limits.nonCoherentAtomSize;
    for(uint32_t i=0;i<state->memory.memoryHeapCount;++i) {
        auto h=state->memory.memoryHeaps[i];
        if((h.flags&VK_MEMORY_HEAP_DEVICE_LOCAL_BIT)&&h.size>state->heap) {
            state->heap=h.size;
            state->localHeap=i;
        }
    }
    VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&id};
    vkGetPhysicalDeviceProperties2(physical,&properties);
    if(std::any_of(std::begin(id.deviceUUID),std::end(id.deviceUUID),[](auto v){return v!=0;})){
        std::string name="07-";
        constexpr char digits[]="0123456789abcdef";
        for(auto v:id.deviceUUID){name+=digits[v>>4];name+=digits[v&15];}
        Size limit=state->heap-state->heap/8;
        if(auto value=std::getenv("VSGRAYSIM_RESIDENCY_MIB")){
            unsigned mib=0;
            auto end=value+std::strlen(value);
            auto parsed=std::from_chars(value,end,mib);
            if(parsed.ec==std::errc{}&&parsed.ptr==end&&mib)limit=std::min(limit,Size(mib)*MiB);
        }
        try{state->ledger=std::make_shared<GpuCacheLedger>(name,limit);}
        catch(const std::exception&){} // driver budget remains available without shared memory
    }
    uint32_t count=0;
    if(vkEnumerateDeviceExtensionProperties(physical,nullptr,&count,nullptr)==VK_SUCCESS&&count) {
        std::vector<VkExtensionProperties> extensions(count);
        if(vkEnumerateDeviceExtensionProperties(physical,nullptr,&count,extensions.data())==VK_SUCCESS)
            for(uint32_t i=0;i<count;++i)
                if(std::strcmp(extensions[i].extensionName,VK_EXT_MEMORY_BUDGET_EXTENSION_NAME)==0)
                    state->budgetDevice=physical;
    }
    auto& r=registry();
    std::lock_guard lock(r.mutex);
    if(!r.devices[device].expired())throw std::logic_error("duplicate Vulkan allocator");
    r.devices[device]=state;
}
VoxelGpuAllocator::~VoxelGpuAllocator(){
    auto& r=registry();
    std::lock_guard lock(r.mutex);
    r.devices.erase(state->device);
}
VoxelGpuAllocator::Stats VoxelGpuAllocator::stats() const {
    std::lock_guard lock(state->mutex);
    return state->counters;
}
std::shared_ptr<void> VoxelGpuAllocator::trackExternal(Size bytes,bool imported) {
    if(!bytes)throw std::invalid_argument("empty external GPU allocation");
    auto counter=imported?&Stats::importedBytes:&Stats::exportedBytes;
    {
        std::lock_guard lock(state->mutex);
        state->counters.*counter+=bytes;state->publish();
    }
    return std::shared_ptr<void>(state.get(),[s=state,counter,bytes](void*) {
        std::lock_guard lock(s->mutex);
        s->counters.*counter-=bytes;s->publish();
    });
}
int VoxelGpuAllocator::sharedImageCreditFd(Size bytes)const {
    if(!state->ledger)return -1;
    const auto used=state->ledger->residentBytes();
    const auto limit=state->ledger->limit();
    if(bytes>limit-std::min(used,limit))return -1;
    return state->ledger->reserveFd(bytes);
}
VoxelGpuAllocator::Budget VoxelGpuAllocator::planBudget(Size heap,Size reserved,Size driver,uint32_t clients) {
    const Size limit=heap-heap/8;
    const Size headroom=std::min(driver,limit-std::min(limit,reserved));
    const Size spare=headroom-std::min(headroom,1024*MiB);
    const auto shares=std::max(1u,clients);
    return {std::min({heap/8,512*MiB,std::max(16*MiB,headroom)})/shares,
            std::min({heap/16,384*MiB,spare/4})/shares,headroom<128*MiB};
}
VkDeviceSize VoxelGpuAllocator::pageBudget(uint32_t clients,VkDeviceSize* returnCache) const {
    const auto plan=budget(clients);
    if(returnCache)*returnCache=plan.retention;
    return plan.working;
}
VoxelGpuAllocator::Budget VoxelGpuAllocator::budget(uint32_t clients) const {
    std::lock_guard lock(state->mutex);
    const auto reserved=state->counters.localReservedBytes+state->counters.exportedBytes;
    // Once per device, not per frame or per window. The driver sees pressure
    // from other processes and non-pooled render targets as well.
    if(state->budgetDevice&&std::chrono::steady_clock::now()>=state->nextSample) {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
        VkPhysicalDeviceMemoryProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2,&budget};
        vkGetPhysicalDeviceMemoryProperties2(state->budgetDevice,&properties);
        const auto available=budget.heapBudget[state->localHeap];
        const auto used=budget.heapUsage[state->localHeap];
        const auto safe=available-available/16;
        state->driverHeadroom=available?safe-std::min(used,safe):VK_WHOLE_SIZE;
        state->sampledReserved=reserved;
        state->nextSample=std::chrono::steady_clock::now()+std::chrono::milliseconds(250);
    }
    // Debit new slabs immediately. Reclaim driver headroom on the next
    // sample only, since unrelated clients may have consumed the freed space.
    auto headroom=state->driverHeadroom;
    if(headroom!=VK_WHOLE_SIZE&&reserved>state->sampledReserved)
        headroom-=std::min(headroom,reserved-state->sampledReserved);
    auto plan=planBudget(state->heap,reserved,headroom,clients);
    if(auto& ledger=state->ledger)
        return planResidency(plan,std::max(reserved,ledger->residentBytes()),ledger->limit(),
                             ledger->clients(),clients,headroom);
    return plan;
}
VoxelGpuAllocator::Budget VoxelGpuAllocator::planResidency(Budget plan,Size bytes,Size limit,
                                                          uint32_t members,uint32_t views,Size driver) {
    plan.globalBytes=bytes;
    plan.globalLimit=limit;
    plan.members=std::max(1u,members);
    views=std::max(1u,views);
    const Size free=limit-std::min(limit,bytes);
    const Size spare=std::min(driver,free)/plan.members/views;
    // Preserve the one-view LOD when there is room for each viewport and
    // a complete in-flight replacement. The shared quota only lends slack,
    // it never takes the current visible set below its local entitlement.
    const Size full=plan.working*views;
    if(!plan.pressure&&spare/2>=full)plan.working=full;
    plan.retention=std::min(plan.retention,spare/4);
    plan.pressure|=free<std::min<Size>(128*MiB,limit/8);
    if(plan.pressure)plan.retention=0;
    return plan;
}

namespace {
VoxelGpuAllocator::Slice bindResource(VkDevice dev,VkBuffer buffer,VkImage image,uint32_t type,bool map,bool addressed=false) {
    std::shared_ptr<VoxelGpuAllocator::State> s;
    {
        auto& r=registry();
        std::lock_guard lock(r.mutex);
        if(auto i=r.devices.find(dev);i!=r.devices.end())s=i->second.lock();
    }
    // Standalone compute helpers can also be used with a borrowed VkDevice.
    const bool borrowed=!s;
    if(borrowed) {s=std::make_shared<VoxelGpuAllocator::State>();s->device=dev;}
    VkMemoryDedicatedRequirements dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_REQUIREMENTS};
    VkMemoryRequirements2 req{VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2,&dedicated};
    if(image) {
        const VkImageMemoryRequirementsInfo2 info{VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2,nullptr,image};
        vkGetImageMemoryRequirements2(dev,&info,&req);
    } else {
        const VkBufferMemoryRequirementsInfo2 info{VK_STRUCTURE_TYPE_BUFFER_MEMORY_REQUIREMENTS_INFO_2,nullptr,buffer};
        vkGetBufferMemoryRequirements2(dev,&info,&req);
    }
    const auto& need=req.memoryRequirements;
    if(type>=VK_MAX_MEMORY_TYPES||!(need.memoryTypeBits&(1u<<type)))throw std::invalid_argument("incompatible GPU allocation type");
    const auto flags=s->memory.memoryTypes[type].propertyFlags;
    const bool coherent=(flags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)!=0;
    const auto atom=map&&!coherent?s->atom:Size(1);
    const auto alignment=std::max(need.alignment,atom);
    const auto chunk=map?4*MiB:16*MiB;
    const bool separate=borrowed||dedicated.requiresDedicatedAllocation||dedicated.prefersDedicatedAllocation||need.size>chunk/2;
    const Size bytes=separate?need.size:(need.size+atom-1)&~(atom-1);
    std::unique_lock lock(s->mutex);
    Size offset=0;
    std::shared_ptr<Block> b;
    // Separate optimal images, linear buffers and mapped host allocations.
    if(!separate)for(auto& candidate:s->blocks) {
        if(candidate->dedicated||candidate->addressed!=addressed||candidate->type!=type||candidate->image!=bool(image)||bool(candidate->mapped)!=map)continue;
        const auto start=candidate->firstFit(bytes,alignment);
        if(start!=VK_WHOLE_SIZE){b=candidate;offset=start;break;}
    }
    if(!b) {
        b=std::make_shared<Block>();
        b->device=dev;b->type=type;b->image=bool(image);
        b->local=flags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        b->capacity=separate?bytes:chunk;b->dedicated=separate;
        VkMemoryDedicatedAllocateInfo target{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,nullptr,image,buffer};
        VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,separate?&target:nullptr,b->capacity,type};
        b->addressed=addressed;
        VkMemoryAllocateFlagsInfo address{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,info.pNext,VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
        if(addressed)info.pNext=&address;
        auto status=vkAllocateMemory(dev,&info,nullptr,&b->memory);
        if(status==VK_ERROR_OUT_OF_DEVICE_MEMORY&&!separate) {
            info.allocationSize=b->capacity=bytes;
            status=vkAllocateMemory(dev,&info,nullptr,&b->memory);
        }
        if(status!=VK_SUCCESS)throw std::runtime_error("voxel GPU memory allocation failed: "+std::to_string(status));
        if(map&&vkMapMemory(dev,b->memory,0,VK_WHOLE_SIZE,0,&b->mapped)!=VK_SUCCESS)
            throw std::runtime_error("voxel persistent mapping failed");
        s->blocks.push_back(b);
        ++s->counters.blocks;
        s->counters.reservedBytes+=b->capacity;
        if(b->local){s->counters.localReservedBytes+=b->capacity;s->publish();}
        s->counters.peakReservedBytes=std::max(s->counters.peakReservedBytes,s->counters.reservedBytes);
    }
    b->used.emplace(offset,bytes);
    s->counters.liveBytes+=bytes;
    ++s->counters.allocations;
    lock.unlock();
    std::shared_ptr<void> lease(b.get(),[s,b,offset](void*){s->release(b,offset);});
    auto result=image?vkBindImageMemory(dev,image,b->memory,offset):vkBindBufferMemory(dev,buffer,b->memory,offset);
    if(result!=VK_SUCCESS)throw std::runtime_error("bind voxel GPU allocation failed: "+std::to_string(result));
    return {b->memory,offset,bytes,map?static_cast<std::byte*>(b->mapped)+offset:nullptr,coherent,std::move(lease)};
}
}
VoxelGpuAllocator::Slice VoxelGpuAllocator::bindAddressBuffer(VkDevice d,VkBuffer b,uint32_t t,bool map){
    return bindResource(d,b,VK_NULL_HANDLE,t,map,true);
}
VoxelGpuAllocator::Slice VoxelGpuAllocator::bindImage(VkDevice d,VkImage i,uint32_t t){
    return bindResource(d,VK_NULL_HANDLE,i,t,false);
}
VoxelGpuAllocator::Slice VoxelGpuAllocator::bindBuffer(VkDevice d,VkBuffer b,uint32_t t,bool map){
    return bindResource(d,b,VK_NULL_HANDLE,t,map);
}
}
