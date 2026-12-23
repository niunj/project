#pragma once
#include <simcore/NativeNavigation.h>
#include <QWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>
#include <QKeyEvent>
#include <algorithm>
#include <functional>
#include <optional>
#include <cmath>
#include <nlohmann/json.hpp>

namespace vsgraysim::gui {
class EarthScreen final : public QWidget {
    using Json=nlohmann::json;
public:
    explicit EarthScreen(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumSize(430,310);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::OpenHandCursor);
        setAccessibleName(tr("三维体素地球"));
    }
    void image(QPixmap next) { frame_ = std::move(next); update(); }
    std::function<void()> changed;
    simcore::geo::nativegeo::EarthNavigation navigation;
    std::optional<Json> target;

    Json camera() const {
        Json camera = {{"preset","workspace"},{"yaw_deg",navigation.yaw},{"pitch_deg",navigation.pitch},
            {"zoom",navigation.zoom},{"pan_x",navigation.panX},{"pan_y",navigation.panY}};
        if (target) camera["focus_m"] = *target;
        return camera;
    }
    void focus(double zoom, std::optional<Json> next = {}) {
        navigation = {};
        target = std::move(next);
        navigation.zoom = zoom;
        changed();
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(rect(),QColor("#091623"));
        if (frame_.isNull()) return;
        auto fitted = frame_.size();
        fitted.scale(size(),Qt::KeepAspectRatio);
        const QRect box(QPoint((width()-fitted.width())/2,(height()-fitted.height())/2),fitted);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawPixmap(box,frame_);
    }
    void mousePressEvent(QMouseEvent* event) override {
        button_ = event->button();
        last_ = event->position();
        pan_ = event->modifiers().testFlag(Qt::ShiftModifier) ||
           (button_ == Qt::LeftButton && event->modifiers().testFlag(Qt::ControlModifier));
        setCursor(Qt::ClosedHandCursor);
        setFocus();
    }
    void mouseReleaseEvent(QMouseEvent*) override {
        button_ = Qt::NoButton;
        setCursor(Qt::OpenHandCursor);
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (button_ == Qt::NoButton) return;
        const auto step = event->position() - last_;
        last_ = event->position();
        if (button_ == Qt::RightButton)
            dolly(std::exp(step.y() * simcore::geo::nativegeo::EarthNavigation::dollyPerPixel));
        else {
            if (pan_) navigation.pan(step.x(),step.y());
            else navigation.orbit(step.x(),step.y());
            changed();
        }
    }
    void mouseDoubleClickEvent(QMouseEvent*) override { focus(1.); }
    void wheelEvent(QWheelEvent* event) override {
        const auto steps = event->angleDelta().y() / 120.;
        dolly(std::pow(simcore::geo::nativegeo::EarthNavigation::zoomPerNotch,steps));
        event->accept();
    }
    void keyPressEvent(QKeyEvent* event) override {
        switch (event->key()) {
        case Qt::Key_Home: focus(920.); return;
        case Qt::Key_End: focus(1.); return;
        case Qt::Key_Left: navigation.orbit(-12,0); break;
        case Qt::Key_Right: navigation.orbit(12,0); break;
        case Qt::Key_Up: navigation.orbit(0,12); break;
        case Qt::Key_Down: navigation.orbit(0,-12); break;
        case Qt::Key_Plus: case Qt::Key_Equal: dolly(simcore::geo::nativegeo::EarthNavigation::zoomPerNotch); return;
        case Qt::Key_Minus: dolly(1. / simcore::geo::nativegeo::EarthNavigation::zoomPerNotch); return;
        default: QWidget::keyPressEvent(event); return;
        }
        changed();
    }
private:
    void dolly(double factor) {
        navigation.zoom = std::clamp(navigation.zoom * factor,.004,1600.);
        changed();
    }
    QPixmap frame_;
    QPointF last_;
    Qt::MouseButton button_ = Qt::NoButton;
    bool pan_ = false;
};

}
