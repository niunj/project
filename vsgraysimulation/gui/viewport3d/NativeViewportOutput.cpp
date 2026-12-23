#include "NativeViewportOutput.h"
#include "NativeViewEnvironment.h"
#include "QtEarthFrameExecutor.h"
#include "NativeImGuiLayer.h"
#include <QWidget>
#include <vsgraysim/earth/NativeEarthViewSession.h>
#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <vsgraysim/render/PublishedCloudVolume.h>
#include <vsgraysim/render/VulkanPlatform.h>

#include <QCoreApplication>
#include <fstream>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QSlider>
#include <QToolTip>
#include <QWindow>
#include <QWidgetAction>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <functional>
#include <optional>
#include <stdexcept>
#include <utility>

namespace vsgraysim::viewport3d {
namespace {

class NativeWindow final : public QtVoxelSurface {
public:
    explicit NativeWindow(NativeViewportHost& source):source_(source) {
        setObjectName(QStringLiteral("nativeVoxelWindow"));
    }
    std::function<bool(QMouseEvent&)> sectionInteraction;
    std::weak_ptr<NativeImGuiLayer> ui;
    bool pendingInput() const {auto layer=ui.lock();return layer&&layer->pending();}
    void installOverlay(render::NativeVoxelRenderer& renderer) override {
        renderer.setOverlayFactory([this](const render::NativeOverlayContext& device)->render::NativeOverlayRecorder {
            if(!source_.hasOverlay())return {};
            auto layer=std::make_shared<NativeImGuiLayer>(vulkanInstance()->vkInstance(),device,
                source_.font);
            ui=layer;
            return [this,layer](VkCommandBuffer cmd,VkExtent2D extent) {
                layer->record(cmd,extent,devicePixelRatio(),source_.drawOverlay);
            };
        });
    }

protected:
    bool event(QEvent* event) override {
        if(auto layer=ui.lock();layer&&layer->input(*event)) {
            source_.markActivity();
            event->accept();
            return true;
        }
        switch(event->type()) {
        case QEvent::KeyPress:
            if(auto* key=static_cast<QKeyEvent*>(event);key->key()==Qt::Key_S&&key->modifiers()==Qt::NoModifier) {
                if(!key->isAutoRepeat()) {
                    togglePerformance();
                    source_.markActivity();
                }
                event->accept();
                return true;
            }
            if(auto* key=static_cast<QKeyEvent*>(event);key->modifiers()==Qt::NoModifier&&
               source_.handleNavigationShortcut(key->key())) {
                event->accept();
                return true;
            }
            [[fallthrough]];
        case QEvent::MouseButtonPress:
            if(event->type()==QEvent::MouseButtonPress&&sectionInteraction&&
               sectionInteraction(*static_cast<QMouseEvent*>(event))) {
                event->accept();
                return true;
            }
            [[fallthrough]];
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::Wheel:
        case QEvent::KeyRelease:
        case QEvent::ShortcutOverride:
            // Both display paths use the very same navigation, pick rays and
            // model/terrain edit callbacks, including their press/drag state.
        case QEvent::MouseMove:
            return source_.dispatchViewportInput(*event,*this);
        case QEvent::Leave:
            source_.dispatchViewportInput(*event,*this);
            unsetCursor();
            break;
        case QEvent::DragEnter:
        case QEvent::DragMove:
        case QEvent::DragLeave:
        case QEvent::Drop:
            return forward(event,source_.owner);
        case QEvent::FocusOut:
        case QEvent::UngrabMouse:
            source_.cancelViewportInput(false);
            break;
        case QEvent::Resize:
        case QEvent::Expose:
            source_.markActivity();
            break;
        default:break;
        }
        return QtVoxelSurface::event(event);
    }

private:
    bool forward(QEvent* event,QObject& target) {
        std::unique_ptr<QEvent> forwarded(event->clone());
        forwarded->setAccepted(false);
        QCoreApplication::sendEvent(&target,forwarded.get());
        event->setAccepted(forwarded->isAccepted());
        source_.markActivity();
        return forwarded->isAccepted();
    }

    NativeViewportHost& source_;
};

class QtNativeVoxelOutput final : public Viewport3DOutput {
public:
    QtNativeVoxelOutput(NativeViewportHost source,bool globeOnly):source_(std::move(source)),globeOnly_(globeOnly) {}
    ~QtNativeVoxelOutput() override {delete container_;}

    void configure(const ViewportConfig& config) override {
        try {
            environment_.apply(executor_.session,config,globeOnly_);
            if(window_)window_->resetHistory();
            failed_=false;
            invalidateFrame();
        } catch(const std::exception& error) {failPresentation(error.what());}
    }

    bool selectMaterialView(render::MaterialView view) override {
        using Mode=render::MaterialView;
        using Layer=render::NativeVoxelLayer;
        Layer layer;
        switch(view) {
        case Mode::Shaded: layer=Layer::Combined; break;
        case Mode::BaseColor: layer=Layer::BaseColor; break;
        case Mode::Normal: layer=Layer::CameraNormal; break;
        case Mode::GeometricNormal: layer=Layer::CameraGeometricNormal; break;
        case Mode::Roughness: layer=Layer::Roughness; break;
        case Mode::Metalness: layer=Layer::Metalness; break;
        case Mode::Occlusion: layer=Layer::Occlusion; break;
        case Mode::Emission: layer=Layer::Emissive; break;
        case Mode::EnvironmentSpecular: layer=Layer::Specular; break;
        case Mode::GlassTransmission: layer=Layer::Transmission; break;
        default: return false;
        }
        if(layer!=layer_) {
            layer_=layer;
            invalidateFrame();
            if(window_)window_->resetHistory();
        }
        return true;
    }

    void setEnabled(bool enabled) override {
        if(enabled==enabled_)return;
        enabled_=enabled;
        if(enabled_) {
            failed_=false;
            invalidateFrame();
        } else leaveNative();
    }

    bool pendingWork() const override {
        return enabled_&&!failed_&&(waiting_||(window_&&window_->pendingInput()));
    }

    bool nativeWindow() const override {return enabled_&&!failed_;}
    bool canDeferCompatibilityScene() const override {
        if(!enabled_||failed_)return false;
        return source_.canPresent();
    }

    void setFrameTime(double seconds) override {frameSeconds_=seconds;}
    Viewport3DOutputFrame render(bool capture) override {
        if(!enabled_||failed_||!source_.owner.isVisible()||!source_.isReady())return {};
        try {
            auto inputs=source_.inputs();
            if((!globeOnly_&&!inputs.snapshot)||(globeOnly_&&!inputs.anchor)) {
                if(active_)leaveNative();
                return {globeOnly_||inputs.awaitingWorld,{}};
            }
            if(!inputs.supported) {
                if(active_)leaveNative();
                return {};
            }
            return draw(inputs,capture);
        }
        catch(const std::exception& error) {
            failPresentation(error.what());
            return {};
        }
    }

private:
    void failPresentation(const char* reason) {
        failed_=true;
        leaveNative(QString::fromUtf8(reason));
        spdlog::warn("Native Qt voxel presentation failed: {}",reason);
    }

    void invalidateFrame() {
        executor_.session.abandonInteractive();
        lastSnapshot_.reset();
        lastCamera_.reset();
        lastFrame_.reset();
        source_.owner.setProperty("nativePresentedSeconds",QVariant{});
        presentedSectionRequest_.reset();
        warmingFrames_=0;
        waiting_=true;
    }

    void leaveNative(const QString& detail={}) {
        if(window_)window_->releaseDevice();
        if(active_) {
            source_.cancelViewportInput(true);
            source_.showOutputWidget(nullptr);
        }
        active_=false;
        invalidateFrame();
        waiting_=false;
        source_.publishOutputStatus(failed_?QStringLiteral("failed"):QStringLiteral("inactive"),detail);
    }

    void showWindow() {
        if(!window_) {
            window_=new NativeWindow(source_);
            window_->sectionInteraction=[this](QMouseEvent& event){return sectionInteraction(event);};
            container_=QWidget::createWindowContainer(window_,&source_.owner);
            container_->setFocusPolicy(Qt::StrongFocus);
            container_->setAcceptDrops(true);
        }
        if(!active_) {
            source_.showOutputWidget(container_);
            // After a QLabel preview, Qt can leave a replacement container
            // hidden under its temporary QWindow parent. Show the container
            // first so Qt reparents the surface before Vulkan acquires it.
            container_->show();
            active_=true;
        }
    }

    void changeSection(std::optional<render::NativeVoxelSection> state) {
        section_=std::move(state);
        source_.markActivity();
    }

    bool sectionInteraction(QMouseEvent& event) {
        if(!(event.modifiers()&Qt::AltModifier)||!lastFrame_||!lastCamera_)return false;
        if(event.button()==Qt::LeftButton&&lastFrame_->view.section) {
            const auto point=event.position();
            const auto uv=engine::ViewPoint::fromPixels(point.x(),point.y(),window_->width(),window_->height());
            if(!uv)return false;
            const auto hit=engine::IViewService::pick(*lastFrame_,*lastCamera_,*uv);
            QString status=QStringLiteral("当前位置没有体素");
            if(hit.status==engine::PickResult::Status::Hit) {
                const auto& id=hit.object;
                const auto& xyz=hit.cell;
                const auto rgba=hit.rgba;
                const auto rgb=((rgba&0xffu)<<16u)|(rgba&0xff00u)|((rgba>>16u)&0xffu);
                status=QStringLiteral("%1 · %2 [%3, %4, %5] · #%6")
                    .arg(QString::fromStdString(id),hit.cap?QStringLiteral("剖面"):QStringLiteral("表面"))
                    .arg(xyz[0]).arg(xyz[1]).arg(xyz[2]).arg(rgb,6,16,QChar('0'));
            }
            source_.owner.setProperty("nativeSectionPick",status);
            QToolTip::showText(event.globalPosition().toPoint(),status,&source_.owner);
            return true;
        }
        if(event.button()!=Qt::RightButton||!lastSnapshot_||lastSnapshot_->objects.empty())return false;
        QMenu menu(&source_.owner);
        auto state=section_.value_or(render::NativeVoxelSection{});
        auto* target=menu.addMenu(QStringLiteral("剖切目标"));
        for(const auto& [id,object]:lastSnapshot_->objects) {
            if(!object.volume)continue;
            auto* item=target->addAction(QString::fromStdString(id));
            item->setCheckable(true);
            item->setChecked(section_&&section_->object==id);
            QObject::connect(item,&QAction::triggered,&menu,[this,state,id]() mutable {
                state.object=id;
                changeSection(state);
            });
        }
        for(uint32_t axis=0;axis<3;++axis) {
            auto* item=menu.addAction(QStringLiteral("沿 %1 轴剖切").arg(QChar(char('X'+axis))));
            item->setCheckable(true);
            item->setChecked(section_&&section_->axis==axis);
            QObject::connect(item,&QAction::triggered,&menu,[this,state,axis]() mutable {
                state.axis=axis;
                changeSection(state);
            });
        }
        auto* slider=new QSlider(Qt::Horizontal,&menu);
        slider->setAccessibleName(QStringLiteral("剖切位置"));
        slider->setRange(0,1000);
        slider->setValue(qRound(state.position*1000.f));
        auto* position=new QWidgetAction(&menu);
        position->setDefaultWidget(slider);
        menu.addAction(position);
        QObject::connect(slider,&QSlider::valueChanged,&menu,[this,state](int value) mutable {
            state.position=float(value)/1000.f;
            changeSection(state);
        });
        auto* flip=menu.addAction(QStringLiteral("反向保留"));
        QObject::connect(flip,&QAction::triggered,&menu,[this,state]() mutable {
            state.reverse=!state.reverse;
            changeSection(state);
        });
        auto* clear=menu.addAction(QStringLiteral("关闭剖切"));
        clear->setEnabled(section_.has_value());
        QObject::connect(clear,&QAction::triggered,&menu,[this]{changeSection(std::nullopt);});
        menu.exec(event.globalPosition().toPoint());
        return true;
    }

    VkExtent2D extent() const {
        const auto ratio=window_&&active_?window_->devicePixelRatio():source_.owner.devicePixelRatioF();
        const auto area=window_&&active_?window_->size():source_.owner.size();
        return {uint32_t(std::max(0,qRound(area.width()*ratio))),
                uint32_t(std::max(0,qRound(area.height()*ratio)))};
    }

    static bool sameCamera(const earth::NativeEarthCamera& a,const earth::NativeEarthCamera& b) {
        return a.frame==b.frame&&a.eye==b.eye&&a.target==b.target&&a.up==b.up&&a.verticalFovRadians==b.verticalFovRadians&&
            a.nearM==b.nearM&&a.farM==b.farM&&a.width==b.width&&a.height==b.height;
    }

    Viewport3DOutputFrame draw(const NativeViewportInputs& inputs,bool capture) {
        auto snapshot=inputs.snapshot;
        earth::NativeEarthCamera cameraInput;
        auto pixels=extent();
        if(capture&&active_&&window_->hasDevice())pixels=window_->renderExtent();
        const bool cameraReady=source_.camera(cameraInput);
        if(!pixels.width||!pixels.height||!cameraReady) {
            if(active_)leaveNative();
            return {};
        }

        cameraInput.width=pixels.width;
        cameraInput.height=pixels.height;
        const auto cockpitRevision=inputs.cockpitRevision;
        const auto tracksRevision=inputs.tracksRevision;
        const auto& overlays=inputs.overlays;
        const bool globalContext=globeOnly_||inputs.includeGlobalContext;
        const bool changed=globalContext!=presentedContext_||(!snapshot&&lastFrame_&&frameSeconds_!=lastFrame_->scene.timeSeconds)||
            snapshot!=lastSnapshot_||!lastCamera_||!sameCamera(cameraInput,*lastCamera_)||
            !lastFrame_||presentedSectionRequest_!=section_||cockpitRevision!=presentedCockpitRevision_||
            overlays!=presentedOverlays_||tracksRevision!=presentedTracksRevision_||
            (active_&&!window_->hasDevice());
        if(changed)warmingFrames_=4;
        const bool timingProbe=source_.owner.property("nativeMeasurePresent").toBool();
        if(!changed)executor_.session.abandonInteractive();
        if(!timingProbe&&!capture&&!changed&&!waiting_&&active_&&window_->isExposed()&&!window_->pendingInput())return {true,{}};

        earth::NativeEarthViewRequest request;
        request.voxelColumns=!qEnvironmentVariableIsSet("VSGRAYSIM_NATIVE_EARTH_COLUMNS")||
            qEnvironmentVariableIntValue("VSGRAYSIM_NATIVE_EARTH_COLUMNS")!=0;
        request.snapshot=snapshot;
        request.simulationSeconds=frameSeconds_;
        if(inputs.anchor)request.fallbackAnchor=*inputs.anchor;
        request.camera=cameraInput;
        request.globeOnly=globeOnly_;
        request.includeGlobalContext=globalContext;
        request.section=section_;
        request.overlays=overlays;
        // Keep the last successfully presented frame for picking. Preparing
        // static terrain and overlay data again on every redraw is unnecessary.
        const bool reuse=!changed&&snapshot&&!lastFrame_->navigating&&!lastFrame_->pendingTiles&&!inputs.appendCockpit;
        std::optional<earth::NativeEarthViewFrame> prepared;
        bool catchingUp=false;
        // Keep synchronous capture and live cockpit/section updates exact.
        // Panning a paused world may overlap terrain work with presentation.
        if(!reuse&&active_&&!capture&&!section_&&!globeOnly_&&snapshot&&snapshot==lastSnapshot_&&
           lastCamera_&&cameraInput!=*lastCamera_&&!inputs.appendCockpit&&
           cameraInput.width==lastCamera_->width&&cameraInput.height==lastCamera_->height) {
            request.navigating=!timingProbe;
            prepared=executor_.session.prepareInteractive(request,cameraInput);
            if(!prepared) {
                waiting_=true;
                return {true,{}};
            }
            catchingUp=cameraInput!=request.camera;
        } else if(!reuse)prepared.emplace(executor_.session.prepare(request));
        auto& frame=reuse?*lastFrame_:*prepared;
        frame.view.layer=layer_;
        waiting_=frame.pendingTiles||warmingFrames_>0;
        if(!frame.drawable) {
            if(!frame.terrainError.empty())throw std::runtime_error(frame.terrainError);
            return {active_||frame.pendingTiles,{}};
        }
        // Section inspection must retain the actual solid, including hidden internals.
        if(!reuse&&!section_&&inputs.appendPlatforms)inputs.appendPlatforms(frame.scene);
        if(!reuse&&inputs.appendTracks)inputs.appendTracks(frame.view);
        const auto beforeHud=frame.view.overlayLines.size();
        if(inputs.appendCockpit)inputs.appendCockpit(frame.scene,frame.view,pixels.width,pixels.height);
        const auto hudLines=frame.view.overlayLines.size()-beforeHud;

        showWindow();
        source_.setViewportInputSize(window_->size());
        if(!window_->isExposed()) {
            if(container_->isVisible()&&!window_->isVisible()&&window_->parent()==container_->windowHandle())
                window_->show();
            waiting_=true;
            return {true,{}};
        }
        auto delivery=executor_.execute(*window_,frame,pixels,capture,timingProbe,
            source_.owner.property("nativeFrameBudgetMs").toFloat());
        if(capture)return {true,std::move(delivery.capture)};
        const auto& result=delivery.presentation;
        waiting_=delivery.pending||catchingUp;
        if(delivery.presented) {
            if(timingProbe) {
                source_.owner.setProperty("nativeMeasureSerial",qulonglong(result.submissionSerial));
                source_.owner.setProperty("nativeMeasureGpuMs",result.previousGpuMs.value_or(-1.));
            }
            lastSnapshot_=std::move(snapshot);
            lastCamera_=cameraInput;
            presentedCockpitRevision_=cockpitRevision;
            presentedOverlays_=overlays;
            presentedTracksRevision_=tracksRevision;
            if(warmingFrames_)--warmingFrames_;
            waiting_|=warmingFrames_>0;
            const auto metrics=engine::IViewService::diagnostics(frame);
            source_.owner.setProperty("nativePresentedCloudHash",QString::fromStdString(metrics.cloudHash));
            source_.owner.setProperty("nativePresentedLayer",uint(layer_));
            source_.owner.setProperty("nativePresentedSeconds",frame.scene.timeSeconds);
            source_.owner.setProperty("nativePresentedTick",qulonglong(metrics.tick));
            source_.owner.setProperty("nativePresentedRevision",qulonglong(metrics.revision));
            source_.owner.setProperty("nativePresentedContentRevision",qulonglong(metrics.contentRevision));
            source_.owner.setProperty("nativeGroundRevision",qulonglong(metrics.groundRevision));
            source_.owner.setProperty("nativeTerrainPending",metrics.pendingTiles);
            source_.owner.setProperty("nativeTerrainTiles",uint(metrics.terrainTiles));
            source_.owner.setProperty("nativePresentedSolidInstances",uint(result.solidInstances));
            source_.owner.setProperty("nativePresentedSolidFallbackCount",uint(result.solidFallbackObjects.size()));
            if(source_.reportRadio)source_.reportRadio(frame.radioValidation);
            source_.owner.setProperty("nativePresentedHudLines",qulonglong(hudLines));
            source_.publishOutputStatus(QStringLiteral("native_vulkan"),QString::fromStdString(frame.terrainError));
            frame.solidFallbackObjects=result.solidFallbackObjects;
            if(!reuse)lastFrame_=std::move(frame);
            presentedContext_=globalContext;
            presentedSectionRequest_=section_;
        }
        return {true,{},delivery.presented};
    }

    NativeViewportHost source_;
    bool presentedContext_=false;
    const bool globeOnly_;
    double frameSeconds_=0.;
    render::NativeVoxelLayer layer_=render::NativeVoxelLayer::Combined;
    NativeViewEnvironment environment_;
    QtEarthFrameExecutor executor_;
    NativeWindow* window_=nullptr;
    QWidget* container_=nullptr;
    earth::VoxelSceneSnapshotPtr lastSnapshot_;
    std::optional<earth::NativeEarthCamera> lastCamera_;
    std::optional<earth::NativeEarthViewFrame> lastFrame_;
    std::optional<render::NativeVoxelSection> section_;
    std::optional<render::NativeVoxelSection> presentedSectionRequest_;
    earth::NativeEarthOverlayOptions presentedOverlays_;
    unsigned warmingFrames_=0;
    uint64_t presentedCockpitRevision_=0;
    uint64_t presentedTracksRevision_=0;
    bool enabled_=true,active_=false,failed_=false,waiting_=false;
};

}

std::unique_ptr<Viewport3DOutput> makeNativeViewportOutput(NativeViewportHost host,bool globeOnly) {
    return std::make_unique<QtNativeVoxelOutput>(std::move(host),globeOnly);
}
}
