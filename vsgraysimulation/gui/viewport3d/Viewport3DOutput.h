#pragma once

#include <QImage>
#include <vsgraysim/render/MaterialView.h>

namespace vsgraysim::viewport3d {

class ViewportConfig;

struct Viewport3DOutputFrame {
    bool ownsPresentation=false;
    QImage capture;
    bool presented=false;
};

// The Qt viewport keeps its input and feature lifetime while a presentation
// adapter decides whether it can display the current scene.
class Viewport3DOutput {
public:
    virtual ~Viewport3DOutput() = default;
    // Called before releasing the previous output on this same Qt host.
    // Only compatible renderers may take over completed, device-local work.
    virtual void adoptResources(Viewport3DOutput&) {}
    virtual void configure(const ViewportConfig&) = 0;
    virtual void setEnabled(bool) = 0;
    virtual bool selectMaterialView(render::MaterialView view) {
        return view==render::MaterialView::Shaded;
    }
    virtual void setFrameTime(double) {}
    virtual Viewport3DOutputFrame render(bool capture) = 0;
    virtual bool pendingWork() const = 0;
    virtual bool nativeWindow() const {return false;}
    virtual bool canDeferCompatibilityScene() const { return false; }
};

}
