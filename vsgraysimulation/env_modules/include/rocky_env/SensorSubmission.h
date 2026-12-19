#pragma once
#include <rocky_env/SensorDevice.h>
#include <stdexcept>
#include <string>
#include <vector>

namespace rockyenv::sensor {
// One monotonic completion domain per serial producer. Waits never hold the
// host queue lock. Older externally supplied devices can use queue retirement.
class SensorSubmission {
public:
    explicit SensorSubmission(SensorDevicePtr host):host_(std::move(host)) {
        if(host_->timeline()) {
            VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,nullptr,VK_SEMAPHORE_TYPE_TIMELINE,0};
            VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,&type};
            check(vkCreateSemaphore(host_->vk(),&info,nullptr,&timeline_),"create sensor timeline");
        }
    }
    SensorSubmission(const SensorSubmission&)=delete;
    ~SensorSubmission() {
        if(pending_)host_->waitIdle();
        if(timeline_)vkDestroySemaphore(host_->vk(),timeline_,nullptr);
    }
    void enqueue(VkSubmitInfo info) {
        if(info.pNext||info.signalSemaphoreCount)throw std::invalid_argument("unexpected sensor submission extensions");
        const uint64_t next=value_+1;
        std::vector<uint64_t> binaryWaits(info.waitSemaphoreCount);
        VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        if(timeline_) {
            timeline.waitSemaphoreValueCount=info.waitSemaphoreCount;
            timeline.pWaitSemaphoreValues=binaryWaits.data();
            timeline.signalSemaphoreValueCount=1;
            timeline.pSignalSemaphoreValues=&next;
            info.pNext=&timeline;
            info.signalSemaphoreCount=1;
            info.pSignalSemaphores=&timeline_;
        }
        check(host_->submit(info),"submit sensor commands");
        value_=next;
        pending_=true;
    }
    void wait(uint64_t timeout=UINT64_MAX) {
        if(!pending_)return;
        VkSemaphoreWaitInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,nullptr,0,1,&timeline_,&value_};
        check(timeline_?vkWaitSemaphores(host_->vk(),&info,timeout):host_->waitIdle(),"wait sensor completion");
        pending_=false;
    }
    void run(VkCommandBuffer cb) {
        VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        info.commandBufferCount=1;
        info.pCommandBuffers=&cb;
        enqueue(info);
        wait();
    }
private:
    static void check(VkResult r,const char* operation) {
        if(r!=VK_SUCCESS)throw std::runtime_error(std::string(operation)+" failed: "+std::to_string(r));
    }
    SensorDevicePtr host_;
    VkSemaphore timeline_{};
    uint64_t value_=0;
    bool pending_=false;
};
}
