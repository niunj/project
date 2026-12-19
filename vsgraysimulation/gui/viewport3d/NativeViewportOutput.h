#pragma once
#include "Viewport3DOutput.h"
#include <vsgraysim/earth/NativeEarthViewSession.h>
#include <functional>
#include <memory>
#include <QRectF>
class QWidget;
class QWindow;
class QEvent;

namespace vsgraysim::viewport3d {

// A synchronous snapshot of presentation inputs. The callbacks below must
// run on the Qt GUI thread. No feature or scene-graph nodes enter the renderer.
struct NativeViewportInputs {
    earth::VoxelSceneSnapshotPtr snapshot;
    std::optional<simcore::geo::GeoAnchor> anchor;
    bool includeGlobalContext=true;
    bool awaitingWorld=false;
    bool supported=true;
    earth::NativeEarthOverlayOptions overlays;
    uint64_t tracksRevision=0,cockpitRevision=0;
    std::function<void(render::NativeVoxelView&)> appendTracks;
    std::function<void(render::NativeVoxelScene&)> appendPlatforms;
    std::function<void(render::NativeVoxelScene&,render::NativeVoxelView&,uint32_t,uint32_t)> appendCockpit;
};

struct NativeViewportHost {
    QWidget& owner;
    std::function<void()> markActivity;
    std::function<bool(int)> handleNavigationShortcut;
    std::function<bool(QEvent&,QWindow&)> dispatchViewportInput;
    std::function<void(bool)> cancelViewportInput;
    std::function<void(QSize)> setViewportInputSize;
    std::function<void(QWidget*)> showOutputWidget;
    std::function<void(const QString&,const QString&)> publishOutputStatus;
    std::function<bool()> isReady;
    std::function<bool()> canPresent;
    std::function<NativeViewportInputs()> inputs;
    std::function<bool(earth::NativeEarthCamera&)> camera;
    std::function<bool()> hasOverlay;
    std::function<QRectF()> drawOverlay;
    std::string font;
    std::function<void(const nlohmann::json&)> reportRadio;
};

std::unique_ptr<Viewport3DOutput> makeNativeViewportOutput(NativeViewportHost,bool globeOnly);
}
