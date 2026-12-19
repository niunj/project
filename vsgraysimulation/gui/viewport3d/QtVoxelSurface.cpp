#include "QtVoxelSurface.h"
#include "ViewportFrameStats.h"
#include <QPlatformSurfaceEvent>
#include <QVersionNumber>
#include <stdexcept>

namespace vsgraysim::viewport3d {
QtVoxelSurface::QtVoxelSurface() {
    setSurfaceType(QSurface::VulkanSurface);
    qtInstance_.setApiVersion(QVersionNumber(1,2));
    if(!qtInstance_.create())throw std::runtime_error("Qt could not create a Vulkan instance");
    setVulkanInstance(&qtInstance_);
    instance_=std::make_shared<render::VulkanInstance>(qtInstance_.vkInstance());
}

QtVoxelSurface::~QtVoxelSurface() {
    releaseDevice();
    destroy();
    setVulkanInstance(nullptr);
}

void QtVoxelSurface::releaseDevice() {renderer_.reset();}
void QtVoxelSurface::togglePerformance() {
    if(!performance_)performance_=std::make_unique<ViewportFrameStats>(this);
    performance_->toggle();
}
bool QtVoxelSurface::gpuTimingRequested() const {return performance_&&performance_->detailed();}
void QtVoxelSurface::recordPerformance(const render::NativeVoxelPresentResult& frame) {
    if(!performance_ && frame.submissionSerial &&
       (frame.status==VK_SUCCESS||frame.status==VK_SUBOPTIMAL_KHR)) {
        performance_=std::make_unique<ViewportFrameStats>(this);
        if(qEnvironmentVariable("VSGRAYSIM_VIEW_STATS")!="0")performance_->toggle();
    }
    if(performance_)performance_->presented(frame);
}

render::NativeVoxelRenderer& QtVoxelSurface::renderer(VkExtent2D extent) {
    if(!renderer_) {
        const auto surface=QVulkanInstance::surfaceForWindow(this);
        if(!surface)throw std::runtime_error("Qt did not expose a Vulkan window surface");
        renderer_=std::make_unique<render::NativeVoxelRenderer>(extent,instance_,
            std::make_shared<render::VulkanSurface>(instance_,surface,false));
        renderer_->setPresentationCallbacks(this,[](void* context) noexcept {
            auto* window=static_cast<QtVoxelSurface*>(context);
            window->qtInstance_.presentAboutToBeQueued(window);
        },[](void* context) noexcept {
            auto* window=static_cast<QtVoxelSurface*>(context);
            window->qtInstance_.presentQueued(window);
        });
        try {installOverlay(*renderer_);} catch(...) {releaseDevice();throw;}
    }
    return *renderer_;
}

bool QtVoxelSurface::event(QEvent* event) {
    if(event->type()==QEvent::PlatformSurface &&
       static_cast<QPlatformSurfaceEvent*>(event)->surfaceEventType()==QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed)
        releaseDevice();
    return QWindow::event(event);
}

void QtVoxelSurface::hideEvent(QHideEvent* event) {
    releaseDevice();
    QWindow::hideEvent(event);
}
}
