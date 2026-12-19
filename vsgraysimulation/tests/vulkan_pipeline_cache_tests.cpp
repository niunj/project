#include "VulkanPipelineCache.h"
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
namespace fs=std::filesystem;
VkPhysicalDeviceProperties gpu{};
std::array<char,64> blob{};
std::vector<size_t> sizes;
int live=0;
bool reject=false;
void check(bool ok) {
    if(!ok)throw std::runtime_error("pipeline cache invariant failed");
}
}

extern "C" {
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice,VkPhysicalDeviceProperties* p) {
    *p=gpu;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreatePipelineCache(VkDevice,const VkPipelineCacheCreateInfo* info,
    const VkAllocationCallbacks*,VkPipelineCache* handle) {
    sizes.push_back(info->initialDataSize);
    if(info->initialDataSize) {
        check(info->initialDataSize==blob.size()&&!std::memcmp(blob.data(),info->pInitialData,blob.size()));
        if(reject)return VK_ERROR_INITIALIZATION_FAILED;
    }
    std::memset(handle,1,sizeof(*handle));
    ++live;
    return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetPipelineCacheData(VkDevice,VkPipelineCache,size_t* bytes,void* data) {
    if(data) {
        check(*bytes>=blob.size());
        std::memcpy(data,blob.data(),blob.size());
    }
    *bytes=blob.size();
    return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL vkDestroyPipelineCache(VkDevice,VkPipelineCache,const VkAllocationCallbacks*) {
    --live;
}
}

int main() {
    using namespace vsgraysim::render::detail;
    std::string temp=(fs::temp_directory_path()/"voxel-vk-XXXXXX").string();
    check(mkdtemp(temp.data())!=nullptr);
    setenv("VSGRAYSIM_PIPELINE_CACHE_DIR",temp.c_str(),1);
    unsetenv("VSGRAYSIM_NO_PIPELINE_CACHE");
    gpu.vendorID=7;gpu.deviceID=3;gpu.pipelineCacheUUID[0]=1;
    VkPipelineCacheHeaderVersionOne h{sizeof(h),VK_PIPELINE_CACHE_HEADER_VERSION_ONE,7,3,{1}};
    std::memcpy(blob.data(),&h,sizeof(h));
    const auto device=reinterpret_cast<VkDevice>(uintptr_t(1));
    auto cycle=[&](std::vector<size_t> expected) {
        sizes.clear();
        openPipelineCache(device,VK_NULL_HANDLE);
        check(sizes==expected&&pipelineCache(device)&&live==1);
        closePipelineCache(device);
        check(!pipelineCache(device)&&!live);
    };
    openPipelineCache(device,VK_NULL_HANDLE);
    checkpointPipelineCache(device);
    check(live==1&&pipelineCache(device)&&!fs::is_empty(temp));
    const auto first=fs::directory_iterator(temp)->path();
    const auto stamp=fs::last_write_time(first);
    checkpointPipelineCache(device);
    check(fs::last_write_time(first)==stamp);
    closePipelineCache(device);
    cycle({blob.size()});
    cycle({blob.size()});
    reject=true;
    cycle({blob.size(),0});
    reject=false;
    auto file=fs::directory_iterator(temp)->path();
    std::fstream(file,std::ios::binary|std::ios::in|std::ios::out).seekp(48).put('!');
    cycle({0});
    ++gpu.driverVersion;
    cycle({0});
    setenv("VSGRAYSIM_NO_PIPELINE_CACHE","1",1);
    openPipelineCache(device,VK_NULL_HANDLE);
    check(!pipelineCache(device)&&!live);
    closePipelineCache(device);
    fs::remove_all(temp);

    for(auto workers:{"1","3"}) {
        setenv("VSGRAYSIM_PIPELINE_WORKERS",workers,1);
        std::array<std::atomic<int>,24> calls{};
        std::vector<PipelineBuild> jobs;
        for(size_t i=0;i<calls.size();++i)jobs.push_back({"job",[&,i] {
            ++calls[i];
            if(i==3)throw std::logic_error("compile");
            std::this_thread::yield();
        }});
        bool caught=false;
        try {buildPipelines(jobs);}catch(const std::logic_error&){caught=true;}
        check(caught);
        for(const auto& count:calls)check(count==1);
    }
}
