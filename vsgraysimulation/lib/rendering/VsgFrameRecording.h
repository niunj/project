#pragma once

#include <vsg/app/RecordAndSubmitTask.h>

namespace vsgraysim::render {
struct PresentationSync {VkSemaphore acquired=VK_NULL_HANDLE, finished=VK_NULL_HANDLE;};
VkResult submitRecordedFrame(vsg::RecordAndSubmitTask&,vsg::FrameStamp&,PresentationSync={});
}
