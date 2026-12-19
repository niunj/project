#pragma once

#include <vulkan/vulkan.h>
#include <span>

namespace vsgraysim::render {

inline void beginVoxelRenderScope(VkCommandBuffer command,VkRenderPass pass,VkFramebuffer target,
    VkRect2D area,std::span<const VkClearValue> clears={},VkSubpassContents contents=VK_SUBPASS_CONTENTS_INLINE) {
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass=pass;
    begin.framebuffer=target;
    begin.renderArea=area;
    begin.clearValueCount=uint32_t(clears.size());
    begin.pClearValues=clears.data();
    vkCmdBeginRenderPass(command,&begin,contents);
}

}
