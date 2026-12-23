#pragma once
#include <rocky_env/SensorDevice.h>
#include <array>
#include <stdexcept>
#include <vector>

namespace rockyenv::sensor::native {
// All markers are on the join queue. The trace interval includes fan-out
// and fan-in; summing durations from several queues would count overlap twice.
class SensorTaskTimer {
    VkDevice device{};
    VkQueryPool pool{};
    double msPerTick{};
    uint64_t mask{};
public:
    explicit SensorTaskTimer(const SensorDevice& host):device(host.vk()){
        uint32_t n=0;
        vkGetPhysicalDeviceQueueFamilyProperties(host.physical(),&n,nullptr);
        std::vector<VkQueueFamilyProperties> families(n);
        vkGetPhysicalDeviceQueueFamilyProperties(host.physical(),&n,families.data());
        auto bits=families.at(host.queueFamily()).timestampValidBits;
        if(!bits)throw std::runtime_error("sensor queue has no GPU timestamps");
        mask=UINT64_MAX>>(64-bits);
        VkPhysicalDeviceProperties p{};
        vkGetPhysicalDeviceProperties(host.physical(),&p);
        msPerTick=p.limits.timestampPeriod*1e-6;
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType=VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount=5;
        if(vkCreateQueryPool(device,&info,nullptr,&pool)!=VK_SUCCESS)
            throw std::runtime_error("sensor timestamp allocation failed");
    }
    ~SensorTaskTimer(){vkDestroyQueryPool(device,pool,nullptr);}
    SensorTaskTimer(const SensorTaskTimer&)=delete;
    void mark(VkCommandBuffer cmd,uint32_t i)const{
        if(!i)vkCmdResetQueryPool(cmd,pool,0,5);
        vkCmdWriteTimestamp(cmd,i?VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,pool,i);
    }
    std::array<double,4> read()const{
        uint64_t ticks[5]{};
        if(vkGetQueryPoolResults(device,pool,0,5,sizeof ticks,ticks,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT)!=VK_SUCCESS)
            throw std::runtime_error("missing sensor GPU timestamps after fence");
        std::array<double,4> result{};
        for(size_t i=0;i<result.size();++i)result[i]=double((ticks[i+1]-ticks[i])&mask)*msPerTick;
        return result;
    }
};
}
