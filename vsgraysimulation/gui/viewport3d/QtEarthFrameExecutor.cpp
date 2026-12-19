#include "QtEarthFrameExecutor.h"
#include <QThread>
#include <stdexcept>

namespace vsgraysim::viewport3d {
QtEarthFrameExecutor::Delivery QtEarthFrameExecutor::execute(
    QtVoxelSurface& window,earth::NativeEarthViewFrame& frame,VkExtent2D extent,
    bool capture,bool measure,float budgetMs) {
    if(window.thread()!=QThread::currentThread())
        throw std::logic_error("Qt Earth frame submitted from outside the window thread");
    if(!frame.drawable||!extent.width||!extent.height||!window.isExposed())
        throw std::logic_error("Qt Earth frame requires a drawable scene and exposed surface");

    auto& renderer=window.renderer(extent);
    Delivery output;
    if(capture) {
        const auto pixels=session.capture(renderer,frame);
        if(!pixels.displayRgba.empty()) {
            const QImage image(pixels.displayRgba.data(),int(pixels.extent.width),int(pixels.extent.height),
                               qsizetype(pixels.extent.width)*4,QImage::Format_RGBA8888);
            output.capture=image.copy();
        }
    } else {
        auto delivery=session.present(renderer,frame,extent,measure||window.gpuTimingRequested(),budgetMs);
        output.presentation=std::move(delivery.result);
        window.recordPerformance(output.presentation);
        output.presented=delivery.presented;
        output.pending=delivery.pending;
    }
    return output;
}
}
