#include "NativeGpuClusters.h"
#include "VulkanComputeDispatch.h"
#include "native_voxel_clusters_comp.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace vsgraysim::render {
namespace {

constexpr uint32_t workGroupWidth=64;
constexpr VkDescriptorSetLayoutBinding clusterBindings[]{
    {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    {2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}
};

constexpr uint64_t saturatingAdd(uint64_t a,uint64_t b) {
    return a>UINT64_MAX-b?UINT64_MAX:a+b;
}

constexpr bool fits(uint64_t used,uint64_t next,uint64_t limit) {
    return used<=limit&&next<=limit-used;
}

uint8_t preferredTier(const NativeClusterPageDemand& demand) {
    const auto missing=NativeClusterPageDemand::missingPage;
    const auto first=std::find_if(demand.pages.begin(),demand.pages.end(),[missing](auto page){return page!=missing;});
    if(first==demand.pages.end())throw std::invalid_argument("native cluster has no drawable geometry tier");
    auto selected=uint8_t(first-demand.pages.begin());
    if(!(demand.targetErrorPixels>0.f))return selected;
    if(demand.gpuTier<demand.pages.size()&&demand.pages[demand.gpuTier]!=missing)return demand.gpuTier;
    for(uint8_t tier=selected+1;tier<demand.pages.size();++tier)
        if(demand.pages[tier]!=missing&&demand.projectedErrorPixels[tier]<=demand.targetErrorPixels)selected=tier;
    return selected;
}

}

float nativeClusterPixelsPerMetre(const NativeMatrix& clip,const std::array<float,4>& sphere,VkExtent2D viewport) {
    const auto conservative=std::numeric_limits<float>::infinity();
    if(!viewport.width||!viewport.height||!(sphere[3]>=0.f)||
        !std::all_of(clip.begin(),clip.end(),[](auto x){return std::isfinite(x);})||
        !std::all_of(sphere.begin(),sphere.end(),[](auto x){return std::isfinite(x);}))return conservative;
    const auto rowLength=[&](size_t row) {
        return std::hypot(double(clip[row]),double(clip[4+row]),double(clip[8+row]));
    };
    const auto centre=[&](size_t row) {
        return double(clip[row])*sphere[0]+double(clip[4+row])*sphere[1]+
            double(clip[8+row])*sphere[2]+clip[12+row];
    };
    const double radius=sphere[3];
    const double wSlope=rowLength(3),nearestW=centre(3)-radius*wSlope;
    if(nearestW<=1.e-4)return conservative;
    const auto screenScale=[&](size_t row,uint32_t pixels) {
        const auto slope=rowLength(row);
        const auto furthestNdc=(std::abs(centre(row))+radius*slope)/nearestW;
        return .5*pixels*(slope+furthestNdc*wSlope)/nearestW;
    };
    return float(std::hypot(screenScale(0,viewport.width),screenScale(1,viewport.height)));
}

VkPhysicalDeviceFeatures2 NativeGpuClusters::deviceFeatures(VkPhysicalDevice physical) {
    VkPhysicalDeviceFeatures2 result{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    if(physical) {
        VkPhysicalDeviceFeatures support{};
        vkGetPhysicalDeviceFeatures(physical,&support);
        result.features.drawIndirectFirstInstance=support.drawIndirectFirstInstance;
    }
    return result;
}

bool NativeGpuClusters::supports(VkPhysicalDevice physical) {
    if(!deviceFeatures(physical).features.drawIndirectFirstInstance)return false;
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical,&properties);
    return properties.limits.maxComputeWorkGroupInvocations>=workGroupWidth&&
        properties.limits.maxComputeWorkGroupSize[0]>=workGroupWidth&&
        properties.limits.maxComputeWorkGroupCount[0]>0&&properties.limits.maxDrawIndirectCount>0;
}

NativeGpuClusters::NativeGpuClusters(VkDevice device,VkPhysicalDevice physical) {
    if(!device||!supports(physical))throw std::invalid_argument("native cluster indirect drawing is unsupported");
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physical,&properties);
    maxGroups_=properties.limits.maxComputeWorkGroupCount[0];
    storageRange_=properties.limits.maxStorageBufferRange;
    compute_=std::make_unique<VulkanComputeDispatch>(device,native_voxel_clusters_comp,clusterBindings,1,sizeof(Push));
}

NativeGpuClusters::~NativeGpuClusters()=default;

void NativeGpuClusters::bindFrame(VkBuffer inputs,VkBuffer commands,VkDescriptorBufferInfo visibility,uint32_t clusters,VkExtent2D viewport,float pixelError,const NativeMatrix& clip,bool counted) {
    parameters_={};
    if(!clusters)return;
    const uint64_t groups=(uint64_t(clusters)+workGroupWidth-1)/workGroupWidth;
    if(!inputs||!commands||!viewport.width||!viewport.height||!std::isfinite(pixelError)||pixelError<0.f)
        throw std::invalid_argument("invalid native cluster pass inputs");
    if(groups>maxGroups_||clusters>UINT32_MAX/NativeGpuCluster::tierCount||
       inputBytes(clusters)>storageRange_||commandBytes(clusters)>storageRange_)
        throw std::length_error("native cluster pass exceeds device dispatch or storage limits");
    const VkDescriptorBufferInfo buffers[]{
        {inputs,0,inputBytes(clusters)},
        {commands,0,commandBytes(clusters)},visibility
    };
    compute_->update(0,{},buffers);
    parameters_.viewport={float(viewport.width),float(viewport.height),pixelError,0.f};
    parameters_.counts={clusters,uint32_t(groups),uint32_t(counted),0};
    parameters_.clip=clip;
}

void NativeGpuClusters::record(VkCommandBuffer command) const {
    if(!parameters_.counts[0])return;
    compute_->bind(command);
    compute_->dispatch(command,0,{parameters_.counts[1],1,1},std::as_bytes(std::span(&parameters_,1)));
}

NativeClusterStreamingPlan planNativeClusterStreaming(std::span<const NativeClusterPageDemand> demands,
    std::span<const NativeClusterPageCost> costs,NativeClusterBudget budget) {
    NativeClusterStreamingPlan plan;
    plan.admittedTiers.resize(demands.size());
    const auto missing=NativeClusterPageDemand::missingPage;
    std::vector<bool> admitted;
    admitted.reserve(costs.size());
    for(const auto& cost:costs)admitted.push_back(cost.resident);
    const auto available=[&](uint32_t page){return page!=missing&&admitted[page];};
    const auto queue=[&](uint32_t page,bool mandatory) {
        if(admitted[page])return true;
        const auto& cost=costs[page];
        const bool inBudget=fits(plan.residentBytes,cost.residentBytes,budget.residentBytes)&&
            fits(plan.uploadBytes,cost.uploadBytes,budget.uploadBytes);
        if(!mandatory&&!inBudget)return false;
        plan.mandatoryOverflow|=!inBudget;
        plan.residentBytes=saturatingAdd(plan.residentBytes,cost.residentBytes);
        plan.uploadBytes=saturatingAdd(plan.uploadBytes,cost.uploadBytes);
        plan.uploads.push_back(page);
        admitted[page]=true;
        return true;
    };

    // Cover the full visible set before scheduling any optional refinement.
    // An already resident refinement can cover a draw without allocating a
    // second baseline for that viewport.
    for(const auto& demand:demands) {
        for(auto page:demand.pages)if(page!=missing&&page>=costs.size())
            throw std::invalid_argument("native cluster references a missing page cost");
        if(demand.targetErrorPixels<=0.f) {
            queue(demand.pages[preferredTier(demand)],true);
            continue;
        }
        if(std::any_of(demand.pages.begin(),demand.pages.end(),available))continue;
        const auto baseline=std::find_if(demand.pages.rbegin(),demand.pages.rend(),[missing](auto page){return page!=missing;});
        if(baseline==demand.pages.rend())throw std::invalid_argument("native cluster has no drawable geometry tier");
        queue(*baseline,true);
    }

    // Only promotions compete for remaining capacity. Resident draws and
    // mandatory single-tier pages never need a host priority sort.
    std::vector<size_t> order;
    for(size_t i=0;i<demands.size();++i)
        if(!available(demands[i].pages[preferredTier(demands[i])]))order.push_back(i);
    const auto priority=[&](size_t i) {
        const float visibleWeight=demands[i].priority;
        return std::isfinite(visibleWeight)?std::max(0.f,visibleWeight):0.f;
    };
    std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){return priority(a)>priority(b);});
    for(auto i:order) {
        const auto& demand=demands[i];
        const auto preferred=preferredTier(demand);
        if(queue(demand.pages[preferred],false))continue;
        // Improve towards the requested screen error as far as the remaining
        // upload budget permits. A finer already resident page is valid too.
        if(std::any_of(demand.pages.begin(),demand.pages.begin()+preferred,available))continue;
        for(size_t tier=preferred+1;tier<demand.pages.size();++tier) {
            const auto page=demand.pages[tier];
            if(page!=missing&&queue(page,false))break;
        }
    }

    std::vector<bool> deferred(costs.size());
    for(size_t i=0;i<demands.size();++i) {
        for(size_t tier=0;tier<demands[i].pages.size();++tier)
            if(available(demands[i].pages[tier]))plan.admittedTiers[i]|=uint8_t(1u<<tier);
        const auto preferred=preferredTier(demands[i]);
        const auto page=demands[i].pages[preferred];
        const auto mask=plan.admittedTiers[i];
        if((mask&uint8_t((1u<<(preferred+1))-1u))==0u&&!deferred[page]) {
            deferred[page]=true;
            ++plan.pendingPromotions;
        }
    }
    return plan;
}

}
