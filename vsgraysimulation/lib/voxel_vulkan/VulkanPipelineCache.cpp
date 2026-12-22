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
#include <future>
#include <unistd.h>
#include <fcntl.h>
#include <sys/file.h>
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
    VkPhysicalDeviceProperties gpu{};
    fs::path path;
    size_t loaded=0;
    uint64_t loadedHash=0;
    struct Saved {size_t size;uint64_t hash;};
    std::future<Saved> writing;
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

// Only host bytes leave the device thread. Bound staging to one outstanding
// export per device. A later batch or close will collect any skipped growth.
// A second process can add material variants while an Earth viewport is
// open. Serialize only file publication, never pipeline creation or drawing.
// A stale checkpoint defers reconciliation until device shutdown.
struct WriterLock {
    explicit WriterLock(const fs::path& path) {
        fs::create_directories(path.parent_path());
        fd=::open((path.string()+".lock").c_str(),O_CREAT|O_RDWR|O_CLOEXEC,0600);
        if(fd>=0&&::flock(fd,LOCK_EX)!=0){::close(fd);fd=-1;}
    }
    ~WriterLock(){if(fd>=0)::close(fd);}
    WriterLock(const WriterLock&)=delete;
    int fd=-1;
};
bool changedOnDisk(const fs::path& path,uint64_t expected) {
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if(!in||in.tellg()<=std::streamoff(headerBytes+8)||in.tellg()>std::streamoff(rolloverBytes+8))return false;
    in.seekg(-8,std::ios::end);
    uint64_t hash=0;
    return in.read(reinterpret_cast<char*>(&hash),8)&&hash!=expected;
}
Cache::Saved persist(fs::path path,std::vector<char> bytes) {
    const auto checksum=fingerprint(bytes);
    fs::create_directories(path.parent_path());
    auto temp=path;
    temp+="."+std::to_string(getpid())+"."+std::to_string(Clock::now().time_since_epoch().count())+".tmp";
    std::ofstream output(temp,std::ios::binary|std::ios::trunc);
    output.write(bytes.data(),bytes.size()).write(reinterpret_cast<const char*>(&checksum),8);
    output.close();
    std::error_code error;
    if(output)fs::rename(temp,path,error);
    if(!output||error){fs::remove(temp,error);return {};}
    return {bytes.size(),checksum};
}

void save(VkDevice device,Cache& cache,bool checkpoint=false) {
    if(cache.writing.valid()) {
        if(checkpoint&&cache.writing.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
        try {
            const auto done=cache.writing.get();
            if(done.size){cache.loaded=done.size;cache.loadedHash=done.hash;}
        } catch(...) {} // Retry at the next joined boundary.
    }
    size_t size=0;
    if(vkGetPipelineCacheData(device,cache.handle,&size,nullptr)!=VK_SUCCESS)return;
    if(profile())std::fprintf(stderr,"voxel pipeline cache loaded=%zu exported=%zu bytes\n",cache.loaded,size);
    if(cache.path.empty()||size<=headerBytes||size>maxBytes||size<cache.loaded||(checkpoint&&size==cache.loaded))return;
    std::vector<char> bytes(size);
    if(vkGetPipelineCacheData(device,cache.handle,&size,bytes.data())!=VK_SUCCESS||size<=headerBytes)return;
    bytes.resize(size);
    // Drivers can evict a variant and replace it without growing. Check
    // equal-size payloads once on teardown, never at a frame checkpoint.
    if(size==cache.loaded&&fingerprint(bytes)==cache.loadedHash)return;
    if(checkpoint) {
        cache.writing=std::async(std::launch::async,[path=cache.path,expected=cache.loadedHash,bytes=std::move(bytes)]() mutable {
            WriterLock lock(path);
            if(lock.fd<0||changedOnDisk(path,expected))return Cache::Saved{};
            return persist(path,std::move(bytes));
        });
        return;
    }
    WriterLock lock(cache.path);
    if(lock.fd<0)return;
    if(changedOnDisk(cache.path,cache.loadedHash)) {
        uint64_t hash=0;
        auto peer=load(cache.path,cache.gpu,hash);
        if(!peer.empty()) {
            VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
            ci.initialDataSize=peer.size();
            ci.pInitialData=peer.data();
            VkPipelineCache other{};
            if(vkCreatePipelineCache(device,&ci,nullptr,&other)!=VK_SUCCESS)return;
            const auto merged=vkMergePipelineCaches(device,cache.handle,1,&other);
            vkDestroyPipelineCache(device,other,nullptr);
            if(merged!=VK_SUCCESS||vkGetPipelineCacheData(device,cache.handle,&size,nullptr)!=VK_SUCCESS||
               size<peer.size()||size>maxBytes)return;
            bytes.resize(size);
            if(vkGetPipelineCacheData(device,cache.handle,&size,bytes.data())!=VK_SUCCESS)return;
            bytes.resize(size);
        }
    }
    persist(cache.path,std::move(bytes));
}
}

void openPipelineCache(VkDevice device,VkPhysicalDevice physical) noexcept {
    if(std::getenv("VSGRAYSIM_NO_PIPELINE_CACHE"))return;
    Cache cache;
    try {
        VkPhysicalDeviceProperties gpu{};
        vkGetPhysicalDeviceProperties(physical,&gpu);
        cache.gpu=gpu;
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
