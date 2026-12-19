#pragma once

#include <vulkan/vulkan.h>
#include <array>
#include <cstdint>

namespace vsgraysim::render {

// Vulkan-ready buffer ranges. The scene owns the referenced allocations.
struct OpaqueIndexedDraw {
    std::array<VkBuffer,8> vertices{};
    std::array<VkDeviceSize,8> offsets{};
    uint32_t firstBinding=0, vertexBindings=0;
    VkBuffer indices=VK_NULL_HANDLE, indirect=VK_NULL_HANDLE;
    VkDeviceSize indexOffset=0;
    VkIndexType indexType=VK_INDEX_TYPE_UINT32;
    VkDrawIndexedIndirectCommand range{};
    VkDeviceSize indirectOffset=0;
    VkDeviceSize countOffset=VK_WHOLE_SIZE;
    uint32_t indirectCount=1,indirectStride=sizeof(VkDrawIndexedIndirectCommand);
};

inline void recordIndexedDraw(VkCommandBuffer command,const OpaqueIndexedDraw& geometry) {
    vkCmdBindVertexBuffers(command,geometry.firstBinding,geometry.vertexBindings,
                           geometry.vertices.data(),geometry.offsets.data());
    vkCmdBindIndexBuffer(command,geometry.indices,geometry.indexOffset,geometry.indexType);
    if(geometry.indirect&&geometry.countOffset!=VK_WHOLE_SIZE) {
        vkCmdDrawIndexedIndirectCount(command,geometry.indirect,geometry.indirectOffset,geometry.indirect,
            geometry.countOffset,geometry.indirectCount,geometry.indirectStride);
    } else if(geometry.indirect) {
        vkCmdDrawIndexedIndirect(command,geometry.indirect,geometry.indirectOffset,geometry.indirectCount,geometry.indirectStride);
    } else {
        const auto& range=geometry.range;
        vkCmdDrawIndexed(command,range.indexCount,range.instanceCount,range.firstIndex,range.vertexOffset,range.firstInstance);
    }
}

}
