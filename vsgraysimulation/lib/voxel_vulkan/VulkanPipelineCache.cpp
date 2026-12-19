#include "VulkanPipelineCache.h"
#include <vsgraysim/task_runtime/TaskGraph.h>
#include <vsgraysim/core/Config.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace vsgraysim::render::detail {
namespace {
namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
// Accumulated revisions of the atmosphere, ocean and material families
// can fill a cache even when the active set is small. Reserve headroom
// for a full pipeline build and retire obsolete variants at the next open.
constexpr size_t maxBytes=384u*1024u*1024u;
constexpr size_t rolloverBytes=320u*1024u*1024u;
constexpr size_t headerBytes=sizeof(VkPipelineCacheHeaderVersionOne);
struct Cache {
    VkPipelineCache handle{};
    fs::path path;
    size_t loaded=0;
    uint64_t loadedHash=0;
};
struct Registry {
    std::mutex mutex;
    std::map<VkDevice,Cache> entries;
};
Registry& registry() {static Registry records;return records;}
bool profile() {return std::getenv("VSGRAYSIM_PIPELINE_TIMINGS")!=nullptr;}

fs::path cacheFile(const VkPhysicalDeviceProperties& gpu) {
    fs::path root;
    if(const char* path=std::getenv("VSGRAYSIM_PIPELINE_CACHE_DIR");path&&*path)root=path;
    else if(const char* xdg=std::getenv("XDG_CACHE_HOME");xdg&&*xdg)root=fs::path(xdg)/"vsgraysim";
    else if(const char* home=std::getenv("HOME");home&&*home)root=fs::path(home)/".cache/vsgraysim";
    else return {};
    std::string id;
    for(auto byte:gpu.pipelineCacheUUID) {
        constexpr char hex[]="0123456789abcdef";
        id+=hex[byte>>4];id+=hex[byte&15];
    }
    return root/("vk1-"+std::to_string(gpu.vendorID)+"-"+std::to_string(gpu.deviceID)+"-"+
        std::to_string(gpu.driverVersion)+"-"+id+".bin");
}

// Validate the full file before passing any opaque driver data to Vulkan.
uint64_t fingerprint(std::span<const char> bytes) {
    uint64_t hash=14695981039346656037ULL;
    for(unsigned char byte:bytes)hash=(hash^byte)*1099511628211ULL;
    return hash;
}
std::vector<char> load(const fs::path& file,const VkPhysicalDeviceProperties& gpu,uint64_t& loadedHash) {
    std::ifstream input(file,std::ios::binary|std::ios::ate);
    if(!input)return {};
    const auto size=input.tellg();
    if(size<=std::streamoff(headerBytes+8)||size>std::streamoff(rolloverBytes+8))return {};
    std::vector<char> bytes(size_t(size)-8);
    uint64_t checksum;
    input.seekg(0);
    if(!input.read(bytes.data(),bytes.size())||!input.read(reinterpret_cast<char*>(&checksum),8)||
        fingerprint(bytes)!=checksum)return {};
    VkPipelineCacheHeaderVersionOne header{};
    std::memcpy(&header,bytes.data(),headerBytes);
    if(header.headerSize!=headerBytes||header.headerVersion!=VK_PIPELINE_CACHE_HEADER_VERSION_ONE||
       header.vendorID!=gpu.vendorID||header.deviceID!=gpu.deviceID||
       std::memcmp(header.pipelineCacheUUID,gpu.pipelineCacheUUID,VK_UUID_SIZE)!=0)return {};
    loadedHash=checksum;
    return bytes;
}

void save(VkDevice device,Cache& cache,bool growthOnly=false) {
    size_t size=0;
    if(vkGetPipelineCacheData(device,cache.handle,&size,nullptr)!=VK_SUCCESS)return;
    if(profile())std::fprintf(stderr,"voxel pipeline cache loaded=%zu exported=%zu bytes\n",cache.loaded,size);
    // Some drivers implement a private disk cache and export only the header.
    if(cache.path.empty()||size<=headerBytes||size>maxBytes||size<cache.loaded)return;
    if(growthOnly&&size==cache.loaded)return;
    std::vector<char> bytes(size);
    if(vkGetPipelineCacheData(device,cache.handle,&size,bytes.data())!=VK_SUCCESS||size<=headerBytes)return;
    bytes.resize(size);
    const auto checksum=fingerprint(bytes);
    if(size==cache.loaded&&checksum==cache.loadedHash)return;
    fs::create_directories(cache.path.parent_path());
    auto temp=cache.path;
    temp+="."+std::to_string(Clock::now().time_since_epoch().count())+".tmp";
    std::ofstream output(temp,std::ios::binary|std::ios::trunc);
    output.write(bytes.data(),bytes.size()).write(reinterpret_cast<const char*>(&checksum),8);
    output.close();
    std::error_code error;
    if(output)fs::rename(temp,cache.path,error);
    if(!output||error)fs::remove(temp,error);
    else {cache.loaded=size;cache.loadedHash=checksum;}
}
}

void openPipelineCache(VkDevice device,VkPhysicalDevice physical) noexcept {
    if(std::getenv("VSGRAYSIM_NO_PIPELINE_CACHE"))return;
    Cache cache;
    try {
        VkPhysicalDeviceProperties gpu{};
        vkGetPhysicalDeviceProperties(physical,&gpu);
        cache.path=cacheFile(gpu);
        auto bytes=load(cache.path,gpu,cache.loadedHash);
        VkPipelineCacheCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
        info.initialDataSize=bytes.size();
        info.pInitialData=bytes.empty()?nullptr:bytes.data();
        if(vkCreatePipelineCache(device,&info,nullptr,&cache.handle)!=VK_SUCCESS) {
            if(bytes.empty())return;
            info.initialDataSize=0;info.pInitialData=nullptr;
            if(vkCreatePipelineCache(device,&info,nullptr,&cache.handle)!=VK_SUCCESS)return;
        }
        cache.loaded=info.initialDataSize;
        auto& r=registry();
        std::lock_guard lock(r.mutex);
        if(!r.entries.try_emplace(device,std::move(cache)).second)
            vkDestroyPipelineCache(device,cache.handle,nullptr);
    } catch(...) {
        if(cache.handle)vkDestroyPipelineCache(device,cache.handle,nullptr);
    }
}

VkPipelineCache pipelineCache(VkDevice device) {
    auto& r=registry();
    std::lock_guard lock(r.mutex);
    const auto it=r.entries.find(device);
    return it==r.entries.end()?VK_NULL_HANDLE:it->second.handle;
}

void checkpointPipelineCache(VkDevice device) noexcept {
    try {
        auto& r=registry();
        std::lock_guard lock(r.mutex);
        auto it=r.entries.find(device);
        if(it!=r.entries.end())save(device,it->second,true);
    } catch(...) {} // optional disk cache
}

void closePipelineCache(VkDevice device) noexcept {
    auto& r=registry();
    auto entry=[&] {std::lock_guard lock(r.mutex);return r.entries.extract(device);}();
    if(entry.empty())return;
    auto& cache=entry.mapped();
    try {save(device,cache);}catch(...) {} // disk failures cannot prevent device teardown
    vkDestroyPipelineCache(device,cache.handle,nullptr);
}

void buildPipelines(std::span<const PipelineBuild> jobs) {
    if(jobs.empty())return;
    int requested=3;
    if(const auto* limit=std::getenv("VSGRAYSIM_PIPELINE_WORKERS"))
        requested=std::clamp(core::boundedInteger<int>(limit,1,std::numeric_limits<int>::max()).value_or(1),1,4);
    const auto count=std::min<size_t>({size_t(requested),jobs.size(),std::max(1u,std::thread::hardware_concurrency())});
    std::vector<std::exception_ptr> errors(jobs.size());
    const auto start=Clock::now();
    const auto compile=[&](size_t i) {
        const auto begin=Clock::now();
        try {jobs[i].compile();}catch(...) {errors[i]=std::current_exception();}
        if(profile())std::fprintf(stderr,"voxel pipeline %.*s %.2f ms\n",int(jobs[i].name.size()),jobs[i].name.data(),
            std::chrono::duration<double,std::milli>(Clock::now()-begin).count());
    };
    if(count==1) {
        for(size_t i=0;i<jobs.size();++i)compile(i);
    } else {
        // Compilation can take seconds. Never occupy streaming or frame
        // staging workers. Keep the join-before-rethrow contract.
        using Pool=tasks::TaskExecutor<1>;
        std::unique_ptr<Pool> workers;
        try {
            workers=std::make_unique<Pool>(Pool::Policy{unsigned(count),{unsigned(count)},{0},jobs.size()});
        } catch(const std::system_error&) {} // fall back under thread pressure
        if(workers) {
            tasks::TaskGraph graph;
            for(size_t i=0;i<jobs.size();++i)graph.add({}, {},[&,i](const auto&){compile(i);});
            graph.run(*workers);
        } else for(size_t i=0;i<jobs.size();++i)compile(i);
    }
    if(profile())std::fprintf(stderr,"voxel pipeline batch jobs=%zu %.2f ms\n",jobs.size(),
        std::chrono::duration<double,std::milli>(Clock::now()-start).count());
    for(const auto& error:errors)if(error)std::rethrow_exception(error);
}
}
