#include <vsgraysim/render/VulkanFrameSubmission.h>

#include <algorithm>

namespace vsgraysim::render {

void VulkanFrameSubmission::command(VkCommandBuffer command) {
    if(command)commands_.push_back(command);
}

void VulkanFrameSubmission::wait(VkSemaphore semaphore,VkPipelineStageFlags stages) {
    if(!semaphore)return;
    if(!stages)stages=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    const auto found=std::find(waits_.begin(),waits_.end(),semaphore);
    if(found!=waits_.end()) {
        stages_[found-waits_.begin()]|=stages;
        return;
    }
    waits_.push_back(semaphore);
    stages_.push_back(stages);
}

void VulkanFrameSubmission::signal(VkSemaphore semaphore) {
    if(semaphore&&std::find(signals_.begin(),signals_.end(),semaphore)==signals_.end())
        signals_.push_back(semaphore);
}

VkSubmitInfo VulkanFrameSubmission::arguments() const {
    VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    info.waitSemaphoreCount=uint32_t(waits_.size());
    info.pWaitSemaphores=waits_.data();
    info.pWaitDstStageMask=stages_.data();
    info.commandBufferCount=uint32_t(commands_.size());
    info.pCommandBuffers=commands_.data();
    info.signalSemaphoreCount=uint32_t(signals_.size());
    info.pSignalSemaphores=signals_.data();
    return info;
}

}
