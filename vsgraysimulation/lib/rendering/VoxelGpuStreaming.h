#pragma once

#include <vsgraysim/scene_runtime/NativeEarthDemand.h>
#include "VulkanComputeDispatch.h"
#include "native_voxel_earth_demand_comp.h"
#include "native_voxel_earth_queue_comp.h"
#include <vsgraysim/render/NativeFrameGraph.h>

namespace vsgraysim::render::detail {

// The transient shortlist stays on device. Only the bounded request batch
// and conservative masks cross to the host after the owning slot fence.
class VoxelGpuStreaming {
    using Demand=NativeEarthDemand;
    static_assert(Demand::side==16&&Demand::levels*Demand::batch<=512&&Demand::batch==16);
    static_assert(sizeof(Demand::Parameters)==80);
    static constexpr VkDescriptorSetLayoutBinding bindings[]{
        {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
    VulkanComputeDispatch kernel;
    uint32_t planner;
public:
    explicit VoxelGpuStreaming(VkDevice device)
        :kernel(device,native_voxel_earth_demand_comp,bindings,1,sizeof(Demand::Parameters)),
         planner(kernel.addKernel(native_voxel_earth_queue_comp)) {}

    void schedule(NativeFrameGraph& graph,Demand::Parameters p,VkBuffer input,VkBuffer scratch,VkBuffer output,VkBuffer queue) {
        using Access=NativeGraphAccess;
        constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        const auto bytes=Demand::storageBytes;
        const std::array sets{VkDescriptorBufferInfo{output,0,sizeof(Demand::Output)},
            VkDescriptorBufferInfo{input,0,sizeof(Demand::Input)},VkDescriptorBufferInfo{scratch,0,bytes},
            VkDescriptorBufferInfo{queue,0,Demand::queueBytes}};
        kernel.update(0,{},sets);
        const auto residency=graph.importBuffer({input,sizeof(Demand::Input),
            VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
        const bool warm=p.budget[2]!=0u;
        const auto persistent=[&](VkBuffer buffer,VkDeviceSize size) {
            return graph.importBuffer({buffer,size,warm?VkPipelineStageFlags(compute):0u,
                warm?VkAccessFlags(VK_ACCESS_SHADER_WRITE_BIT):0u,warm});
        };
        const auto requests=persistent(output,sizeof(Demand::Output));
        const auto jobs=persistent(queue,Demand::queueBytes);
        const NativeGraphBufferUse indirect{jobs,0,VK_WHOLE_SIZE,compute|VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
            VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_INDIRECT_COMMAND_READ_BIT,Access::Read};
        const auto modify=[&](NativeGraphBufferId id) {
            return NativeGraphBufferUse{id,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_WRITE_BIT|
                (warm?VkAccessFlags(VK_ACCESS_SHADER_READ_BIT):0u),warm?Access::ReadWrite:Access::Write};
        };
        graph.addPass({"schedule dirty Earth levels",{},
            {{residency,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},modify(jobs),modify(requests)},
            {},[this,p](VkCommandBuffer cmd){
                kernel.bind(cmd,planner);
                kernel.dispatch(cmd,0,{1,1,1},std::as_bytes(std::span(&p,1)));
            }});
        const auto sorted=graph.importBuffer({scratch,bytes,p.budget[2]?VkPipelineStageFlags(compute):0u,
            p.budget[2]?VkAccessFlags(VK_ACCESS_SHADER_WRITE_BIT):0u,p.budget[2]!=0});
        const auto firstNode=sizeof(Demand::Shortlist);
        auto build=p;
        build.limits[3]|=4u;
        graph.addPass({"update resident Earth quadtree",{},
            {indirect,{sorted,firstNode,Demand::treeBytes,compute,VK_ACCESS_SHADER_WRITE_BIT|
                    (p.budget[2]?VkAccessFlags(VK_ACCESS_SHADER_READ_BIT):0u),p.budget[2]?Access::ReadWrite:Access::Write},
             {requests,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write}},
            {},[this,build,queue](VkCommandBuffer cmd){
                kernel.bind(cmd);
                kernel.dispatchIndirect(cmd,0,queue,0,std::as_bytes(std::span(&build,1)));
            }});
        graph.addPass({"select Earth streaming pages",{},
            {indirect,{residency,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
             {requests,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write},
             {sorted,firstNode,Demand::treeBytes,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
             {sorted,0,firstNode,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write}},
            {},[this,p,queue](VkCommandBuffer cmd) {
                kernel.bind(cmd);
                kernel.dispatchIndirect(cmd,0,queue,16,std::as_bytes(std::span(&p,1)));
            }});
        p.limits[3]|=2u;
        graph.addPass({"compact Earth streaming requests",{},
            {indirect,{sorted,0,firstNode,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
             {sorted,firstNode,Demand::treeBytes,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
             {requests,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,Access::ReadWrite}},
            {},[this,p,queue](VkCommandBuffer cmd) {
                kernel.bind(cmd);
                kernel.dispatchIndirect(cmd,0,queue,32,std::as_bytes(std::span(&p,1)));
            }});
        graph.addPass({"publish Earth streaming pages",{},
            {{requests,0,VK_WHOLE_SIZE,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT,Access::Read}},{},{}});
    }
};
}
