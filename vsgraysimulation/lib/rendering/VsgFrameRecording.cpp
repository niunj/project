#include "VsgFrameRecording.h"
#include <vsgraysim/render/VulkanFrameSubmission.h>
#include <vsg/ui/FrameStamp.h>

namespace vsgraysim::render {

VkResult submitRecordedFrame(vsg::RecordAndSubmitTask& task,vsg::FrameStamp& frame,PresentationSync presentation) {
    if(const auto result=task.start();result!=VK_SUCCESS)return result;

    auto early=task.transferTask
        ?task.transferTask->transferData(vsg::TransferTask::TRANSFER_BEFORE_RECORD_TRAVERSAL)
        :vsg::TransferTask::TransferResult{};
    if(early.result!=VK_SUCCESS)return early.result;
    auto recorded=vsg::RecordedCommandBuffers::create();
    if(const auto result=task.record(recorded,vsg::ref_ptr<vsg::FrameStamp>(&frame));result!=VK_SUCCESS)return result;
    auto late=task.transferTask
        ?task.transferTask->transferData(vsg::TransferTask::TRANSFER_AFTER_RECORD_TRAVERSAL)
        :vsg::TransferTask::TransferResult{};
    if(late.result!=VK_SUCCESS)return late.result;

    if(recorded->empty()) {
        if(early.dataTransferredSemaphore)task.transferTask->assignTransferConsumedCompletedSemaphore(
            vsg::TransferTask::TRANSFER_BEFORE_RECORD_TRAVERSAL,early.dataTransferredSemaphore);
        if(late.dataTransferredSemaphore)task.transferTask->assignTransferConsumedCompletedSemaphore(
            vsg::TransferTask::TRANSFER_AFTER_RECORD_TRAVERSAL,late.dataTransferredSemaphore);
        return presentation.acquired?VK_ERROR_INITIALIZATION_FAILED:VK_SUCCESS;
    }

    auto completion=task.fence();
    VulkanFrameSubmission submit;
    submit.wait(presentation.acquired,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    submit.signal(presentation.finished);
    for(const auto& commands:recorded->buffers()) {
        completion->dependentCommandBuffers().emplace_back(commands);
        if(commands->level()==VK_COMMAND_BUFFER_LEVEL_PRIMARY)submit.command(commands->vk());
    }
    const auto wait=[&](const vsg::ref_ptr<vsg::Semaphore>& semaphore) {
        if(!semaphore)return;
        submit.wait(semaphore->vk(),semaphore->pipelineStageFlags());
        completion->dependentSemaphores().push_back(semaphore);
    };
    const auto signal=[&](const vsg::ref_ptr<vsg::Semaphore>& semaphore) {
        submit.signal(semaphore->vk());
        completion->dependentSemaphores().push_back(semaphore);
    };
    for(const auto& window:task.windows) {
        const auto slot=window->imageIndex();
        if(slot>=window->numFrames())continue;
        const auto& frame=window->frame(slot);
        wait(frame.imageAvailableSemaphore);
        signal(frame.renderFinishedSemaphore);
    }
    for(const auto& semaphore:task.waitSemaphores)wait(semaphore);
    for(const auto& semaphore:task.signalSemaphores)signal(semaphore);
    wait(early.dataTransferredSemaphore);
    wait(late.dataTransferredSemaphore);
    if(early.dataTransferredSemaphore)signal(task.earlyTransferConsumerCompletedSemaphore);
    if(late.dataTransferredSemaphore)signal(task.lateTransferConsumerCompletedSemaphore);

    // Transfers, shadow submission and viewport presentation may share this
    // queue. Keep its existing Vulkan serialization while using our packet.
    const auto result=task.queue->submit(submit.arguments(),completion);
    if(result==VK_SUCCESS) {
        if(early.dataTransferredSemaphore)task.transferTask->assignTransferConsumedCompletedSemaphore(
            vsg::TransferTask::TRANSFER_BEFORE_RECORD_TRAVERSAL,task.earlyTransferConsumerCompletedSemaphore);
        if(late.dataTransferredSemaphore)task.transferTask->assignTransferConsumedCompletedSemaphore(
            vsg::TransferTask::TRANSFER_AFTER_RECORD_TRAVERSAL,task.lateTransferConsumerCompletedSemaphore);
    } else {
        completion->resetFenceAndDependencies();
    }
    return result;
}

}
