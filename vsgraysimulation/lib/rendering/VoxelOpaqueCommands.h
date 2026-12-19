#pragma once

#include <vsgraysim/render/VoxelDrawRange.h>
#include <span>

namespace vsgraysim::render {

using DrawMatrix=std::array<float,16>;

struct VoxelOpaqueCommand {
    VkPipeline pipeline=VK_NULL_HANDLE;
    VkPipelineLayout layout=VK_NULL_HANDLE;
    VkShaderStageFlags pushStages=0;
    std::array<VkDescriptorSet,4> sets{};
    uint32_t setCount=0;
    DrawMatrix modelView{};
    OpaqueIndexedDraw geometry;
    double depth=0.;
};

// Record into the caller's active graphics pass. The host supplies the
// viewport, attachments, synchronization and lifetime of the handles.
uint32_t recordVoxelOpaqueCommands(VkCommandBuffer,const DrawMatrix& projection,
                                  std::span<const VoxelOpaqueCommand>);

}
