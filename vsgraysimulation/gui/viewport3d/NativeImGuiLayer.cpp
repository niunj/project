#include "NativeImGuiLayer.h"
#include <imgui.h>
#include "VulkanUiPass.h"

#include <QMouseEvent>
#include <QWheelEvent>
#include <algorithm>



namespace vsgraysim::viewport3d {
namespace {
int buttonIndex(Qt::MouseButton button) {
    switch(button) {
    case Qt::LeftButton:return 0;
    case Qt::RightButton:return 1;
    case Qt::MiddleButton:return 2;
    default:return -1;
    }
}
}
struct NativeImGuiLayer::State {
    State(VkInstance instance,const render::NativeOverlayContext& device,const std::string& font)
        :ui(render::UiDevice{instance,device.physical,device.device,device.family,device.queue,device.pass,
             2,std::max(device.imageCount,device.framesInFlight),VK_SAMPLE_COUNT_1_BIT,device.queueMutex.get()},font) {}
    render::VulkanUiPass ui;
    QRectF region;
    int dirty=3;
    Qt::MouseButtons captured;
};

NativeImGuiLayer::NativeImGuiLayer(VkInstance instance,const render::NativeOverlayContext& device,const std::string& font)
    :state_(std::make_unique<State>(instance,device,font)) {}
NativeImGuiLayer::~NativeImGuiLayer()=default;
bool NativeImGuiLayer::pending() const {return state_->dirty>0;}
bool NativeImGuiLayer::input(QEvent& event) {
    auto& s=*state_;
    return s.ui.input([&] {
        auto& io=ImGui::GetIO();
        switch(event.type()) {
        case QEvent::MouseMove:
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseButtonRelease: {
            auto& mouse=static_cast<QMouseEvent&>(event);
            const auto point=mouse.position();
            const auto button=mouse.button();
            const auto index=buttonIndex(button);
            const bool hover=s.region.contains(point);
            io.AddMousePosEvent(float(point.x()),float(point.y()));
            s.dirty=3;
            if(event.type()==QEvent::MouseMove)
                return s.captured!=Qt::NoButton||(mouse.buttons()==Qt::NoButton&&hover);
            if(index<0)return false;
            const bool down=event.type()!=QEvent::MouseButtonRelease;
            if(down?!hover:!s.captured.testFlag(button))return false;
            s.captured.setFlag(button,down);
            io.AddMouseButtonEvent(index,down);
            return true;
        }
        case QEvent::Wheel: {
            const auto& wheel=static_cast<QWheelEvent&>(event);
            if(!s.region.contains(wheel.position()))return false;
            io.AddMousePosEvent(float(wheel.position().x()),float(wheel.position().y()));
            io.AddMouseWheelEvent(wheel.angleDelta().x()/120.f,wheel.angleDelta().y()/120.f);
            s.dirty=3;
            return true;
        }
        case QEvent::FocusOut:
        case QEvent::UngrabMouse:
            for(int b=0;b<3;++b)io.AddMouseButtonEvent(b,false);
            s.captured={};
            [[fallthrough]];
        case QEvent::Leave:
            io.AddMousePosEvent(-FLT_MAX,-FLT_MAX);s.dirty=2;break;
        default:break;
        }
        return false;
    });
}
void NativeImGuiLayer::record(VkCommandBuffer commands,VkExtent2D extent,double pixelRatio,const std::function<QRectF()>& draw) {
    auto& s=*state_;
    s.ui.record(commands,extent,pixelRatio,[&]{s.region=draw();});
    if(s.dirty>0)--s.dirty;
}
}
