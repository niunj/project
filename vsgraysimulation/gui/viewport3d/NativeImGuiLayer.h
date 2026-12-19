#pragma once
#include <vsgraysim/render/NativeVoxelPresentation.h>
#include <QRectF>
#include <string>
class QEvent;
namespace vsgraysim::viewport3d {
// One context per presentation generation. No ownership of the viewport or its features.
class NativeImGuiLayer {
public:
    NativeImGuiLayer(VkInstance,const render::NativeOverlayContext&,const std::string& font);
    ~NativeImGuiLayer();
    bool input(QEvent&);
    bool pending() const;
    void record(VkCommandBuffer,VkExtent2D,double pixelRatio,const std::function<QRectF()>& draw);
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
