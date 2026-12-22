#include "VoxelOpaqueCommands.h"

namespace vsgraysim::render {

uint32_t recordVoxelOpaqueCommands(VkCommandBuffer target,const DrawMatrix& projection,
                                  std::span<const VoxelOpaqueCommand> draws,const VoxelPipelineMap* remap) {
    VkPipeline boundPipeline=VK_NULL_HANDLE;
    VkPipelineLayout boundLayout=VK_NULL_HANDLE;
    std::array<VkDescriptorSet,4> boundSets{};
    const VoxelOpaqueCommand* previous=nullptr;
    uint32_t recorded=0;
    for(const auto& draw:draws) {
        if(boundPipeline!=draw.pipeline) {
            boundPipeline=draw.pipeline;
            VkPipeline active=boundPipeline;
            if(remap)for(const auto& [src,dst]:*remap)if(src==active){active=dst;break;}
            vkCmdBindPipeline(target,VK_PIPELINE_BIND_POINT_GRAPHICS,active);
        }
        if(boundLayout!=draw.layout||boundSets!=draw.sets) {
            boundLayout=draw.layout;
            boundSets=draw.sets;
            uint32_t slot=0;
            while(slot<draw.setCount) {
                if(!boundSets[slot]) {
                    ++slot;
                    continue;
                }
                const auto first=slot++;
                while(slot<draw.setCount&&boundSets[slot])++slot;
                vkCmdBindDescriptorSets(target,VK_PIPELINE_BIND_POINT_GRAPHICS,boundLayout,first,slot-first,
                                        boundSets.data()+first,0,nullptr);
            }
        }
        // Projection is shared by every draw in a camera or shadow page.
        // Conservatively republish both ranges on a layout or stage change.
        const bool changedPushRange=!previous||previous->layout!=draw.layout||previous->pushStages!=draw.pushStages;
        if(draw.pushStages&&changedPushRange)
            vkCmdPushConstants(target,boundLayout,draw.pushStages,0,sizeof(projection),projection.data());
        if(draw.pushStages&&(changedPushRange||draw.modelView!=previous->modelView))
            vkCmdPushConstants(target,boundLayout,draw.pushStages,sizeof(projection),sizeof(draw.modelView),draw.modelView.data());
        recordIndexedDraw(target,draw.geometry);
        previous=&draw;
        ++recorded;
    }
    return recorded;
}

}
