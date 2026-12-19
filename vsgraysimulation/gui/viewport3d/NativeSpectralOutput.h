#pragma once
#include "Viewport3DOutput.h"
#include <vsgraysim/earth/NativeEarthViewSession.h>
#include <functional>
#include <memory>
#include <string>
class QWidget;
class QEvent;

namespace vsgraysim::viewport3d {
struct SpectralViewportHost {
    QWidget& owner;
    std::function<void(QEvent*)> forwardInput;
    std::function<void()> cancelInteraction;
    std::function<void(QWidget*)> showOutput;
    std::function<earth::VoxelSceneSnapshotPtr()> snapshot;
    std::function<bool(earth::NativeEarthCamera&)> camera;
    std::function<void(const QString&,const QString&)> status;
};
std::unique_ptr<Viewport3DOutput> makeNativeSpectralOutput(SpectralViewportHost,const std::string& band);
}
