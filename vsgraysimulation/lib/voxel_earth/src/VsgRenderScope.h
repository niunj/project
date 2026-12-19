#pragma once

#include "VulkanRenderScope.h"
#include <vsg/app/RecordTraversal.h>
#include <vsg/app/RenderGraph.h>
#include <vsg/vk/State.h>
#include <stdexcept>

namespace vsgraysim::render {

// VSG supplies the compile context and scene visitor. The shared Vulkan
// backend records the render scope for both scene and environment passes.
class VsgRenderScope : public vsg::Inherit<vsg::RenderGraph,VsgRenderScope> {
public:
    using Inherit::accept;
    void accept(vsg::RecordTraversal& traversal) const override {
        if(!framebuffer)throw std::logic_error("voxel render scope has no framebuffer");
        const auto pass=renderPass?renderPass:framebuffer->getRenderPass();
        if(!pass)throw std::logic_error("voxel render scope has no render pass");
        const auto command=traversal.getCommandBuffer()->vk();
        auto* state=traversal.getState();
        state->viewportStateHint=viewportStateHint;
        beginVoxelRenderScope(command,*pass,*framebuffer,renderArea,clearValues,contents);
        viewportState->set(renderArea.offset.x,renderArea.offset.y,renderArea.extent.width,renderArea.extent.height);
        if(viewportStateHint&vsg::DYNAMIC_VIEWPORTSTATE) {
            state->pushView(viewportState);
            traverse(traversal);
            state->popView(viewportState);
        } else {
            traverse(traversal);
        }
        vkCmdEndRenderPass(command);
    }
};

}
