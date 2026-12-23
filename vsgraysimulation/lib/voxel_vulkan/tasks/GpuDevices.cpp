#include "GpuDevices.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <numeric>
#include <tuple>
#include <cstdlib>
#include <stdexcept>
#include <string_view>

namespace vsgraysim::gpu_tasks {
namespace {
std::string_view setting(const char* name){
    auto s=std::getenv(name);
    return s?s:"";
}
const Device& lookup(const std::vector<Device>& list,std::string_view key){
    unsigned index{};
    auto result=std::from_chars(key.data(),key.data()+key.size(),index);
    if(result.ec==std::errc{}&&result.ptr==key.end()&&index<list.size())return list[index];
    for(auto& d:list)if(d.uuid==key)return d;
    throw std::invalid_argument("Vulkan device unavailable: "+std::string(key));
}
uint32_t available(render::VulkanAdapter a){
    uint32_t n=0;
    vkGetPhysicalDeviceQueueFamilyProperties(a.physical,&n,nullptr);
    std::vector<VkQueueFamilyProperties> props(n);
    vkGetPhysicalDeviceQueueFamilyProperties(a.physical,&n,props.data());
    return props.at(a.graphics).queueCount;
}
}
uint32_t queueCount(render::VulkanAdapter a){
    if(std::getenv("VSGRAYSIM_NATIVE_SINGLE_QUEUE"))return 1;
    uint32_t limit=4;
    auto s=setting("VSGRAYSIM_GPU_QUEUES");
    if(!s.empty()){
        auto result=std::from_chars(s.data(),s.data()+s.size(),limit);
        if(result.ec!=std::errc{}||result.ptr!=s.end()||limit<1||limit>8)
            throw std::invalid_argument("VSGRAYSIM_GPU_QUEUES must be 1..8");
    }
    return std::min(limit,available(a));
}
std::vector<Device> devices(VkInstance instance,VkSurfaceKHR surface){
    std::vector<VkPhysicalDevice> handles;
    VkResult status;
    do {
        uint32_t count=0;
        if(vkEnumeratePhysicalDevices(instance,&count,nullptr)!=VK_SUCCESS||!count)
            throw std::runtime_error("no Vulkan devices");
        handles.resize(count);
        status=vkEnumeratePhysicalDevices(instance,&count,handles.data());
        handles.resize(count);
    }while(status==VK_INCOMPLETE);
    if(status!=VK_SUCCESS)throw std::runtime_error("cannot enumerate Vulkan devices");
    std::vector<Device> result;
    for(auto handle:handles){
        Device d;
        try {d.adapter=render::selectVulkanAdapter(instance,surface,handle);}
        catch(const std::runtime_error&){continue;}
        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 p{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&id};
        vkGetPhysicalDeviceProperties2(handle,&p);
        for(auto b:id.deviceUUID){
            constexpr auto digits="0123456789abcdef";
            d.uuid+=digits[b>>4];d.uuid+=digits[b&15];
        }
        d.name=p.properties.deviceName;
        d.discrete=p.properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
        d.software=p.properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_CPU;
        d.queues=available(d.adapter);
        VkPhysicalDeviceShaderAtomicFloatFeaturesEXT atom{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_FLOAT_FEATURES_EXT};
        VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES,&atom};
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,&v12};
        vkGetPhysicalDeviceFeatures2(handle,&features);
        d.atomicAdd=atom.shaderSharedFloat32AtomicAdd;
        d.timeline=v12.timelineSemaphore;
        uint32_t count=0;
        vkEnumerateDeviceExtensionProperties(handle,nullptr,&count,nullptr);
        std::vector<VkExtensionProperties> ext(count);
        bool budget=vkEnumerateDeviceExtensionProperties(handle,nullptr,&count,ext.data())==VK_SUCCESS&&
            std::any_of(ext.begin(),ext.end(),[](auto& x){return std::string_view(x.extensionName)==VK_EXT_MEMORY_BUDGET_EXTENSION_NAME;});
        VkPhysicalDeviceMemoryBudgetPropertiesEXT heap{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT};
        VkPhysicalDeviceMemoryProperties2 mem{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2,budget?&heap:nullptr};
        vkGetPhysicalDeviceMemoryProperties2(handle,&mem);
        for(uint32_t i=0;i<mem.memoryProperties.memoryHeapCount;++i){
            auto& h=mem.memoryProperties.memoryHeaps[i];
            if(!(h.flags&VK_MEMORY_HEAP_DEVICE_LOCAL_BIT))continue;
            d.localBytes+=h.size;
            d.freeBytes+=budget?heap.heapBudget[i]-std::min(heap.heapUsage[i],heap.heapBudget[i]):h.size;
        }
        result.push_back(std::move(d));
    }
    if(result.empty())throw std::runtime_error("no compatible Vulkan devices");
    return result;
}
std::vector<Device> measurementDevices(VkInstance instance,bool requireAtomic){
    auto all=devices(instance);
    auto ids=setting("VSGRAYSIM_SENSOR_GPUS");
    if(auto id=setting("VSGRAYSIM_SENSOR_GPU");!id.empty())ids=id;
    std::vector<Device> result;
    if(!ids.empty()){
        while(true){
            auto pos=ids.find(',');
            auto& d=lookup(all,ids.substr(0,pos));
            if(requireAtomic&&!d.atomicAdd)throw std::invalid_argument("assigned GPU lacks shared float add");
            if(std::any_of(result.begin(),result.end(),[&](auto& a){return a.uuid==d.uuid;}))
                throw std::invalid_argument("duplicate GPU assignment");
            result.push_back(d);
            if(pos==ids.npos)break;
            ids.remove_prefix(pos+1);
        }
    }else{
        for(auto& d:all)if(!requireAtomic||d.atomicAdd)result.push_back(d);
        if(result.empty())throw std::runtime_error("no measurement GPU supports required float atomics");
        if(std::any_of(result.begin(),result.end(),[](auto& d){return d.discrete;}))
            std::erase_if(result,[](auto& d){return !d.discrete;});
        else if(std::any_of(result.begin(),result.end(),[](auto& d){return !d.software;}))
            std::erase_if(result,[](auto& d){return d.software;});
        std::stable_sort(result.begin(),result.end(),[](auto& a,auto& b){return a.freeBytes>b.freeBytes;});
    }
    return result;
}
std::vector<std::vector<std::string>> place(std::span<const Device> cards,std::span<const Demand> groups){
    std::vector<std::vector<std::string>> order(groups.size());
    std::vector<uint64_t> remaining;
    std::vector<double> load(cards.size());
    for(auto& d:cards)remaining.push_back(d.freeBytes);
    std::vector<size_t> pending(groups.size());
    std::iota(pending.begin(),pending.end(),0);
    for(auto& g:groups)if(!std::isfinite(g.cost)||g.cost<=0)
        throw std::invalid_argument("invalid GPU group cost");
    // Place constrained groups before flexible ones. The remaining budget
    // is an admission estimate, not a guarantee about other processes.
    std::stable_sort(pending.begin(),pending.end(),[&](auto a,auto b){
        return std::tie(groups[a].requiresAtomic,groups[a].cost)>
               std::tie(groups[b].requiresAtomic,groups[b].cost);
    });
    for(auto i:pending){
        const auto& g=groups[i];
        std::vector<size_t> eligible;
        for(size_t j=0;j<cards.size();++j)
            if(!g.requiresAtomic||cards[j].atomicAdd)eligible.push_back(j);
        if(eligible.empty())throw std::runtime_error("no compatible GPU for measurement group");
        auto rank=[&](size_t j){
            return std::tuple{remaining[j]<g.reservedBytes,load[j],j};
        };
        std::sort(eligible.begin(),eligible.end(),[&](auto a,auto b){return rank(a)<rank(b);});
        for(auto j:eligible)order[i].push_back(cards[j].uuid);
        auto j=eligible.front();
        remaining[j]-=std::min(remaining[j],g.reservedBytes);
        load[j]+=g.cost;
    }
    return order;
}
Device choose(VkInstance instance,Role role,VkSurfaceKHR surface){
    auto key=setting(role==Role::View?"VSGRAYSIM_RENDER_GPU":role==Role::Environment?
        "VSGRAYSIM_ENVIRONMENT_GPU":"VSGRAYSIM_SENSOR_GPU");
    if(role==Role::Measurement&&key.empty()&&!setting("VSGRAYSIM_SENSOR_GPUS").empty())
        return measurementDevices(instance,false).front();
    auto list=devices(instance);
    auto physical=key.empty()?render::selectVulkanAdapter(instance,surface).physical:lookup(list,key).adapter.physical;
    auto found=std::find_if(list.begin(),list.end(),[&](auto& d){return d.adapter.physical==physical;});
    if(found==list.end())throw std::runtime_error("Vulkan device disappeared during selection");
    auto d=*found;
    if(surface)d.adapter=render::selectVulkanAdapter(instance,surface,physical);
    return d;
}
}
