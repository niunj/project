#pragma once
#include <vsgraysim/adapters/NativeViewService.h>
#include "QtVoxelSurface.h"
#include <QImage>

namespace vsgraysim::viewport3d {

// All entry points run on the surface owner thread. The scene snapshot and
// camera are independent of how the host collects input and draws its HUD.
class QtEarthFrameExecutor {
public:
    QtEarthFrameExecutor()=default;
    QtEarthFrameExecutor(const QtEarthFrameExecutor&)=delete;
    QtEarthFrameExecutor& operator=(const QtEarthFrameExecutor&)=delete;
    struct Delivery {
        render::NativeVoxelPresentResult presentation{};
        QImage capture;
        bool presented=false,pending=false;
    };
private:
    std::unique_ptr<engine::IViewService> view_=engine::createView();
public:
    engine::IViewService& session=*view_;
    Delivery execute(QtVoxelSurface&,earth::NativeEarthViewFrame&,VkExtent2D,
                     bool capture=false,bool measure=false,float budgetMs=0.f);
};
}
