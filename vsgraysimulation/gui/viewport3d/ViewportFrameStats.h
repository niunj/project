#pragma once

#include <vsgraysim/render/NativeVoxelPresentation.h>

#include <QElapsedTimer>
#include <QDebug>
#include <QPainter>
#include <QRasterWindow>
#include <QTimer>

#include <algorithm>
#include <vector>

namespace vsgraysim::viewport3d {

class ViewportFrameStats final : public QRasterWindow {
public:
    explicit ViewportFrameStats(QWindow* viewport) : QRasterWindow(viewport) {
        setFlags(Qt::FramelessWindowHint | Qt::WindowTransparentForInput | Qt::WindowDoesNotAcceptFocus);
        setTitle(QStringLiteral("视口性能"));
        setObjectName(QStringLiteral("voxelFrameStats"));
        resize(184,30);
        setPosition(12,12);
        idle_.setSingleShot(true);
        idle_.setInterval(1100);
        connect(&idle_,&QTimer::timeout,this,[this] {
            interval_.invalidate();
            frames_=0;
            gpu_.clear();
            idleState_=true;
            update();
        });
    }

    // Only the detailed mode requests GPU timestamps. The compact counter
    // uses completed present calls and never asks the renderer for a readback.
    bool detailed() const {return detailed_ && isVisible();}

    void toggle() {
        if(!isVisible()) {
            detailed_=false;
            resize(184,30);
            show();
        } else if(!detailed_) {
            detailed_=true;
            resize(326,104);
        } else {
            hide();
            idle_.stop();
            interval_.invalidate();
            gpu_.clear();
            frames_=0;
            fps_=gpuMedian_=gpuP95_=0.;
            return;
        }
        raise();
        update();
    }

    void presented(const render::NativeVoxelPresentResult& frame) {
        if(!isVisible()||!frame.submissionSerial||
           (frame.status!=VK_SUCCESS&&frame.status!=VK_SUBOPTIMAL_KHR))return;
        extent_=frame.extent;
        idle_.start();
        if(detailed()&&frame.previousGpuMs)gpu_.push_back(*frame.previousGpuMs);
        if(!interval_.isValid()) {
            interval_.start();
            idleState_=false;
            update();
            return;
        }
        ++frames_;
        const auto milliseconds=interval_.elapsed();
        if(milliseconds<500)return;
        fps_=1000.*frames_/double(milliseconds);
        if(logTiming_)qInfo()<<"Viewport stats FPS"<<fps_<<"exposed"<<isExposed()<<"detail"<<detailed_;
        if(!gpu_.empty()) {
            std::sort(gpu_.begin(),gpu_.end());
            gpuMedian_=gpu_[gpu_.size()/2];
            gpuP95_=gpu_[gpu_.size()-1-(gpu_.size()/20)];
        }
        frames_=0;
        gpu_.clear();
        interval_.restart();
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.fillRect(QRect(QPoint(),size()),QColor(16,27,36));
        painter.setPen(QColor(193,225,233));
        if(!detailed_) {
            const auto text=idleState_?QStringLiteral("FPS · 按需暂停"):
                fps_>0.?QStringLiteral("%1 FPS").arg(fps_,0,'f',1):QStringLiteral("FPS · 采样中");
            painter.drawText(9,20,text);
            painter.setPen(QColor(153,181,193));
            painter.drawText(123,20,QStringLiteral("S 详情"));
            return;
        }
        painter.drawText(12,21,QStringLiteral("视口性能"));
        painter.setPen(Qt::white);
        const auto status=idleState_?QStringLiteral("按需暂停"):
            fps_>0.?QStringLiteral("%1 FPS   ·   帧间隔 %2 ms").arg(fps_,0,'f',1).arg(1000./fps_,0,'f',1):
            QStringLiteral("正在采样");
        painter.drawText(12,45,status);
        const auto gpu=gpuMedian_>0.?QStringLiteral("GPU 中位数 %1 ms   ·   P95 %2 ms")
            .arg(gpuMedian_,0,'f',1).arg(gpuP95_,0,'f',1):QStringLiteral("GPU 耗时 —");
        painter.drawText(12,67,gpu);
        painter.setPen(QColor(153,181,193));
        painter.drawText(12,89,QStringLiteral("%1 × %2   ·   S 隐藏").arg(extent_.width).arg(extent_.height));
    }

private:
    QElapsedTimer interval_;
    QTimer idle_;
    VkExtent2D extent_{};
    std::vector<double> gpu_;
    unsigned frames_=0;
    double fps_=0.,gpuMedian_=0.,gpuP95_=0.;
    bool idleState_=false,detailed_=false;
    const bool logTiming_=qEnvironmentVariableIsSet("VSGRAYSIM_PIPELINE_TIMINGS");
};

}
