#include <vsgraysim/render/PreviewUiCommand.h>
#include "VulkanUiPass.h"
#include <vsg/vk/CommandBuffer.h>
#include <vsg/vk/Queue.h>
#include <vsg/vk/RenderPass.h>
#include <vsg/vk/PhysicalDevice.h>
#include <vsg/vk/Instance.h>
#include <stdexcept>
namespace vsgraysim::render {
PreviewUiCommand::PreviewUiCommand(vsg::ref_ptr<vsg::Window> window,int family,
                                   uint32_t minimumImages,const std::string& font)
    :window_(std::move(window)) {
    auto device=window_->getOrCreateDevice();
    auto* physical=device->getPhysicalDevice();
    if(family<0)family=physical->getQueueFamily(VK_QUEUE_GRAPHICS_BIT);
    if(family<0)throw std::runtime_error("Preview window has no graphics family");
    auto queue=device->getQueue(uint32_t(family));
    if(!queue)throw std::runtime_error("Preview window has no graphics queue");
    auto pass=window_->getOrCreateRenderPass();
    // Preview initialization runs on the window thread before the first submit.
    ui_=std::make_unique<VulkanUiPass>(UiDevice{*device->getInstance(),*physical,*device,
         uint32_t(family),queue->vk(),*pass,minimumImages,uint32_t(window_->numFrames()),
         pass->maxSamples,nullptr},font);
}
PreviewUiCommand::~PreviewUiCommand()=default;
void PreviewUiCommand::add(std::function<bool()> draw) {
    if(draw)draws_.push_back(std::move(draw));
}
void PreviewUiCommand::record(vsg::CommandBuffer& commands) const {
    ui_->record(commands.vk(),window_->extent2D(),1.,[this]{
        for(const auto& draw:draws_)draw();
    });
}
}
