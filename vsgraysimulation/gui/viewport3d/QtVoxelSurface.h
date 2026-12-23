#pragma once
#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <QVulkanInstance>
#include <QWindow>
#include <memory>

namespace vsgraysim::viewport3d {
class ViewportFrameStats;

// Qt owns the WSI surface. The renderer owns its swapchain and in-flight
// resources. This class has no scene, application, or navigation dependency.
class QtVoxelSurface : public QWindow {
public:
    QtVoxelSurface();
    ~QtVoxelSurface() override;
    render::NativeVoxelRenderer& renderer(VkExtent2D extent);
    void releaseDevice();
    bool hasDevice() const {return bool(renderer_);}
    VkExtent2D renderExtent() const {return renderer_?renderer_->renderExtent():VkExtent2D{};}
    void resetHistory() {if(renderer_)renderer_->resetHistory();}
    void togglePerformance();
    bool gpuTimingRequested() const;
    void recordPerformance(const render::NativeVoxelPresentResult&);
protected:
    const auto& sharedInstance()const noexcept{return instance_;}
    virtual void installOverlay(render::NativeVoxelRenderer&) {}
    bool event(QEvent*) override;
    void hideEvent(QHideEvent*) override;
private:
    QVulkanInstance qtInstance_;
    std::shared_ptr<render::VulkanInstance> instance_;
    std::unique_ptr<render::NativeVoxelRenderer> renderer_;
    std::unique_ptr<ViewportFrameStats> performance_;
};
}
