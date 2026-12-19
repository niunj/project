#pragma once

#include "VulkanGraphicsPipeline.h"
#include <vsg/app/View.h>
#include <vsg/nodes/StateGroup.h>
#include <vsg/state/GraphicsPipeline.h>
#include <vsg/utils/ShaderCompiler.h>
#include <vsg/vk/CommandBuffer.h>
#include <vsg/vk/Context.h>
#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <utility>
#include <vector>

namespace vsgraysim::render {

// Preserves published material metadata for the scene and streaming adapters.
// Vulkan pipeline ownership lives here and cached handles are scoped by view.
class VsgGraphicsPipelineBinding : public vsg::Inherit<vsg::BindGraphicsPipeline,VsgGraphicsPipelineBinding> {
public:
    explicit VsgGraphicsPipelineBinding(vsg::ref_ptr<vsg::GraphicsPipeline> description)
        :Inherit(std::move(description)) {}

    int compare(const vsg::Object& rhs) const override {return vsg::BindGraphicsPipeline::compare(rhs);}

    void compile(vsg::Context& context) override {
        std::lock_guard lock(mutex_);
        std::erase_if(pipelines_,[](const auto& entry) {
            return entry.second.tracksView&&!entry.second.view.valid();
        });
        const Key key{context.deviceID,context.viewID};
        if(pipelines_.contains(key))return;
        if(!context.renderPass)throw std::logic_error("voxel graphics requires an active render pass");
        vsg::GraphicsPipelineStates combined;
        vsg::mergeGraphicsPipelineStates(context.mask,combined,context.defaultPipelineStates);
        vsg::mergeGraphicsPipelineStates(context.mask,combined,pipeline->pipelineStates);
        vsg::mergeGraphicsPipelineStates(context.mask,combined,context.overridePipelineStates);
        auto& shaders=pipeline->stages;
        if(std::any_of(shaders.begin(),shaders.end(),[](const auto& stage){return stage->module->code.empty();})) {
            auto compiler=context.getOrCreateShaderCompiler();
            if(!compiler||!compiler->compile(shaders))throw std::runtime_error("compile voxel material shaders");
        }
        pipeline->layout->compile(context);
        struct ScratchScope {
            vsg::ScratchMemory& memory;
            ~ScratchScope(){memory.release();}
        } scratch{*context.scratchMemory};
        std::vector<VkPipelineShaderStageCreateInfo> shaderInfo;
        shaderInfo.reserve(shaders.size());
        for(auto& shader:shaders) {
            if(!(shader->mask&context.mask))continue;
            shader->compile(context);
            shaderInfo.emplace_back();
            shader->apply(context,shaderInfo.back());
        }
        VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        info.stageCount=uint32_t(shaderInfo.size());
        info.pStages=shaderInfo.data();
        info.layout=pipeline->layout->vk(context.deviceID);
        info.renderPass=*context.renderPass;
        info.subpass=pipeline->subpass;
        for(const auto& state:combined)state->apply(context,info);
        pipelines_.emplace(key,Entry{context.device,context.view,context.view.valid(),
            std::make_unique<VulkanGraphicsPipeline>(context.device->vk(),info)});
    }

    void record(vsg::CommandBuffer& command) const override {
        const auto handle=compiledPipeline(command.deviceID,command.viewID);
        if(!handle)throw std::logic_error("voxel graphics was not compiled for this view");
        vkCmdBindPipeline(command.vk(),VK_PIPELINE_BIND_POINT_GRAPHICS,handle);
        command.setCurrentPipelineLayout(pipeline->layout);
    }

    VkPipeline compiledPipeline(uint32_t deviceId,uint32_t viewId) const {
        std::lock_guard lock(mutex_);
        const auto entry=pipelines_.find(Key{deviceId,viewId});
        return entry==pipelines_.end()?VK_NULL_HANDLE:entry->second.native->handle();
    }

private:
    using Key=std::pair<uint32_t,uint32_t>;
    struct Entry {
        vsg::ref_ptr<vsg::Device> device;
        vsg::observer_ptr<vsg::View> view;
        bool tracksView;
        std::unique_ptr<VulkanGraphicsPipeline> native;
    };
    mutable std::mutex mutex_;
    std::map<Key,Entry> pipelines_;
};

inline void bindNativeVoxelGraphics(vsg::StateGroup& group) {
    for(auto& state:group.stateCommands) {
        const auto* bind=state->cast<vsg::BindGraphicsPipeline>();
        if(!bind)continue;
        state=VsgGraphicsPipelineBinding::create(bind->pipeline);
    }
}

}
