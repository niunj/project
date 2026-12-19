/// @file Viewport3DView.cpp
#include <QWindow>
#include <QCoreApplication>
#include "Viewport3DView.h"
#include "Viewport3DOutput.h"

#include "FeatureRegistry.h"
#include "IViewportFeature.h"
#include "VsgQtWidget.h"
#include "EarthView.h"
#include "EarthViewFeature.h"
#include "EnvFeatures.h"
#include "ReferenceGridFeature.h"
#include "TrailFeature.h"
#include "TrajectoryFeature.h"
#include "VoxelSceneFeature.h"
#include <vsgraysim/earth/NativeEarthViewSession.h>

#include <QDateTime>
#include <QApplication>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QEvent>
#include <QMimeData>
#include <QStackedLayout>

#include <vsg/app/Camera.h>
#include <vsg/app/ProjectionMatrix.h>
#include <vsg/app/ViewMatrix.h>
#include <vsg/nodes/Group.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <string_view>
#include <utility>

namespace vsgraysim { namespace viewport3d {
namespace {

bool affectsOutputEnvironment(const std::string& id) {return id==SkyFeature::kId||id==CloudFeature::kId||id==OceanFeature::kId||id==EarthView::kId;}

void publishLegacyMaterial(EarthViewFeature& earth,render::MaterialView mode) {
    const auto resources=earth.cloudResources();
    if(!resources||!resources->surfaceMaterialView)return;
    auto& uniform=*resources->surfaceMaterialView;
    uniform.value().x=static_cast<float>(mode);
    uniform.dirty();
}

bool compatibilityOverlay(const char* id) {
    const std::string_view feature(id);
    return feature==ReferenceGridFeature::kId||feature==TrajectoryFeature::kId||feature==TrailFeature::kId;
}

}

bool Viewport3DView::setMaterialView(render::MaterialView mode) {
    auto* earth = featureAs<EarthViewFeature>(EarthViewFeature::kId);
    if (!earth) return false;
    widget_->setMaterialDiagnostic(mode!=render::MaterialView::Shaded);
    material_view_=mode;
    setOutputEnabled(output_enabled_);
    if(!widget_->inputOnly())publishLegacyMaterial(*earth,mode);
    markActivity();
    return true;
}

Viewport3DView::Viewport3DView(QWidget* parent)
    : QWidget(parent)
{
    output_stack_=new QStackedLayout(this);
    output_stack_->setContentsMargins(0,0,0,0);
    widget_ = new gui::VsgQtWidget(this);
    output_stack_->addWidget(widget_);
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);

    ctx_.widget_ = widget_;
    ctx_.feature_lookup_ = [this](const std::string& id) {
        return feature(id);
    };

    connect(widget_, &gui::VsgQtWidget::vsgReady, this, &Viewport3DView::onVsgReady);
    connect(widget_,&gui::VsgQtWidget::lightingResidencyChanged,this,[this] {
        if(widget_->lightingVisible())markActivity();
    });
    connect(widget_,&gui::VsgQtWidget::devicePagesChanged,this,[this] {
        if(widget_->lightingVisible())markActivity();
    });
    connect(&frame_timer_, &QTimer::timeout, this, &Viewport3DView::onTimerTick);
    widget_->installEventFilter(this);   // 交互事件 → 按需渲染唤醒源
}

Viewport3DView::~Viewport3DView()
{
    frame_timer_.stop();
    output_.reset();
    // 场景仍存活时卸载特性 (摘节点/断回调)。
    for (auto& f : features_)
        if (f->attached()) f->onDetach(ctx_);
}

// ---------------------------------------------------------------------------
// Feature assembly
// ---------------------------------------------------------------------------
void Viewport3DView::applyConfig(const ViewportConfig& cfg)
{
    configuration_=cfg;
    material_view_=render::MaterialView::Shaded;
    if(output_) {
        output_->configure(configuration_);
        setOutputEnabled(output_enabled_);
    }
    widget_->setMaterialDiagnostic(false);
    for (auto& f : features_)
        if (f->attached()) f->onDetach(ctx_);
    features_.clear();
    ctx_.setTerrainQuery(nullptr);   // terrain_layer 重建时重新注册

    for (const auto& e : cfg.entries()) {
        auto f = FeatureRegistry::instance().create(e.id);
        if (!f) continue;
        f->setEnabled(e.enabled);
        if (e.params.is_object() && !e.params.empty()) f->configure(e.params);
        if (scene_ready_) attachFeature(f.get());
        features_.push_back(std::move(f));
    }
    widget_->requestSceneHdr(feature(EarthView::kId)&&feature(VoxelSceneFeature::kId));
    spdlog::info("Viewport3DView: config applied ({} features, ready={})",
                 features_.size(), scene_ready_);
}

bool Viewport3DView::addFeature(const std::string& id, const nlohmann::json& params)
{
    if (feature(id)) {   // 已存在 → 仅更新参数
        configureFeature(id, params);
        return true;
    }
    auto f = FeatureRegistry::instance().create(id);
    if (!f) return false;
    if (params.is_object() && !params.empty()) f->configure(params);
    if (scene_ready_) attachFeature(f.get());
    features_.push_back(std::move(f));
    configuration_.add(id,params);
    if(output_&&affectsOutputEnvironment(id))output_->configure(configuration_);
    return true;
}

void Viewport3DView::removeFeature(const std::string& id)
{
    auto it = std::find_if(features_.begin(), features_.end(),
                           [&](const std::unique_ptr<IViewportFeature>& f) {
                               return f->id() == id;
                           });
    if (it == features_.end()) return;
    if (id==EarthViewFeature::kId) widget_->setMaterialDiagnostic(false);
    if ((*it)->attached()) (*it)->onDetach(ctx_);
    features_.erase(it);
    configuration_.remove(id);
    if(output_&&affectsOutputEnvironment(id))output_->configure(configuration_);
}

void Viewport3DView::setFeatureEnabled(const std::string& id, bool on)
{
    if(auto* f=feature(id)) {
        f->setEnabled(on);
        configuration_.setEnabled(id,on);
        if(output_&&affectsOutputEnvironment(id))output_->configure(configuration_);
        markActivity();
    }
}

void Viewport3DView::updateEnvironment(const nlohmann::json& atmosphere,const nlohmann::json& ocean) {
    // Publish one generation for sky, cloud and water. A feature can be
    // intentionally unattached while the native output owns rendering.
    auto next=configuration_;
    auto common=atmosphere;
    if(common.contains("cloud_cover"))common["cover"]=common["cloud_cover"];
    if(common.contains("cloud_base"))common["cumulus_altitude"]=common["cloud_base"];
    for(const auto* id:{SkyFeature::kId,CloudFeature::kId,OceanFeature::kId}) {
        auto* environment=featureAs<EnvFeatureBase>(id);
        if(!environment)continue;
        auto params=common;
        if(std::string_view(id)==OceanFeature::kId&&ocean.is_object())params.update(ocean);
        next.add(id,params);
        environment->setAtmosphereParams(params);
    }
    configuration_=std::move(next);
    if(output_)output_->configure(configuration_);
    markActivity();
}

void Viewport3DView::configureFeature(const std::string& id,
                                      const nlohmann::json& params)
{
    if (auto* f = feature(id)) {
        f->configure(params);
        configuration_.add(id,params);
        if(output_&&affectsOutputEnvironment(id))output_->configure(configuration_);
        markActivity();
    }
}

void Viewport3DView::setOutput(std::unique_ptr<Viewport3DOutput> next) {
    if(output_&&next)next->adoptResources(*output_);
    output_.reset();
    output_=std::move(next);
    if(output_) {
        output_->configure(configuration_);
        setOutputEnabled(output_enabled_);
    }
    markActivity();
}

void Viewport3DView::setOutputEnabled(bool enabled) {
    output_enabled_=enabled;
    if(output_)output_->setEnabled(enabled&&output_->selectMaterialView(material_view_));
    widget_->deferCompatibilityRenderer(output_&&output_->nativeWindow());
    markActivity();
}

void Viewport3DView::setViewportInputSize(QSize size) {widget_->setInteractionExtent(size);}

bool Viewport3DView::dispatchViewportInput(QEvent& event,QWindow& window) {
    widget_->setInteractionExtent(window.size());
    std::unique_ptr<QEvent> forwarded(event.clone());
    forwarded->setAccepted(false);
    QCoreApplication::sendEvent(widget_,forwarded.get());
    event.setAccepted(forwarded->isAccepted());
    if(event.type()==QEvent::MouseMove)window.setCursor(widget_->cursor());
    markActivity();
    return event.isAccepted();
}

void Viewport3DView::cancelViewportInput(bool resetExtent) {
    if(resetExtent)widget_->setInteractionExtent();
    widget_->cancelPointerInteraction();
}

void Viewport3DView::showOutputWidget(QWidget* output) {
    QWidget* next=output?output:widget_;
    const auto* current=output_stack_->currentWidget();
    if(current==next)return;
    const auto* focus=QApplication::focusWidget();
    const bool restoreFocus=current&&(current->hasFocus()||(focus&&current->isAncestorOf(focus)));
    if(output_stack_->indexOf(next)<0)output_stack_->addWidget(next);
    output_stack_->setCurrentWidget(next);
    if(restoreFocus)next->setFocus();
}

void Viewport3DView::focusInteraction() {
    if(auto* active=output_stack_->currentWidget())active->setFocus();
}

void Viewport3DView::publishOutputStatus(const QString& backend,const QString& detail) {
    if(property("renderBackend").toString()==backend&&property("nativeRenderError").toString()==detail)return;
    setProperty("renderBackend",backend);
    setProperty("nativeRenderError",detail);
    emit outputStatusChanged(backend,detail);
}

bool Viewport3DView::readPresentationCamera(earth::NativeEarthCamera& result) {
    widget_->refreshCameraClip();
    const auto* source=camera();
    if(!source)return false;
    const auto pose=source->viewMatrix.cast<vsg::LookAt>();
    const auto projection=source->projectionMatrix.cast<vsg::Perspective>();
    if(!pose||!projection)return false;
    result.eye={pose->eye.x,pose->eye.y,pose->eye.z};
    result.target={pose->center.x,pose->center.y,pose->center.z};
    result.up={pose->up.x,pose->up.y,pose->up.z};
    result.verticalFovRadians=float(vsg::radians(projection->fieldOfViewY));
    result.nearM=projection->nearDistance;
    result.farM=projection->farDistance;
    return true;
}

IViewportFeature* Viewport3DView::feature(const std::string& id) const
{
    for (const auto& f : features_)
        if (f->id() == id) return f.get();
    return nullptr;
}

void Viewport3DView::attachFeature(IViewportFeature* f)
{
    if (!f || f->attached()) return;
    // Sky, clouds and ocean are evaluated by NativeEarthViewSession. Keep
    // their configuration available without constructing duplicate draws.
    if(widget_->inputOnly()&&dynamic_cast<EnvFeatureBase*>(f))return;
    // Synchronous scene opens can publish during onAttach, before frame 1.
    // Decide ownership before that publication to avoid preparing two worlds.
    if(auto* voxel=dynamic_cast<VoxelSceneFeature*>(f))
        voxel->preferNativeScene(widget_->inputOnly()||(output_&&output_->canDeferCompatibilityScene()));
    f->onAttach(ctx_);
    f->attached_ = true;
}

void Viewport3DView::onVsgReady()
{
    ctx_.world_root_ = widget_->rootGroup();
    scene_ready_ = true;
    for (auto& f : features_)
        if (!f->attached()) attachFeature(f.get());
    emit vsgReady();
}

// ---------------------------------------------------------------------------
// Frame drive
// ---------------------------------------------------------------------------
void Viewport3DView::setAutoFrame(bool on, int target_fps)
{
    auto_frame_ = on;
    if (on) {
        // This override affects viewport repaint cadence only. The simulation
        // clock and measurement schedules retain their original step.
        const int requested=qEnvironmentVariableIntValue("VSGRAYSIM_VIEW_FPS");
        if(requested>0)target_fps=std::clamp(requested,1,240);
        setProperty("nativeFrameBudgetMs",1000.f/std::max(1,target_fps));
        frame_timer_.setTimerType(Qt::PreciseTimer);
        frame_timer_.setInterval(std::max(1, 1000 / std::max(1, target_fps)));
        frame_timer_.start();
    } else {
        frame_timer_.stop();
    }
}

void Viewport3DView::setIdleSuspend(bool on, int idle_ms)
{
    idle_suspend_ = on;
    idle_ms_ = std::max(200, idle_ms);
    last_activity_ms_ = QDateTime::currentDateTime().toMSecsSinceEpoch();
    if (on && suspended_ && auto_frame_) {
        frame_timer_.start();
        suspended_ = false;
    }
}

void Viewport3DView::markActivity()
{
    last_activity_ms_ = QDateTime::currentDateTime().toMSecsSinceEpoch();
    if (suspended_ && auto_frame_) {
        frame_timer_.start();
        suspended_ = false;
    }
}

bool Viewport3DView::eventFilter(QObject* obj, QEvent* ev)
{
    // 交互事件 (含子控件) 视为活动, 唤醒空闲停帧。
    switch (ev->type()) {
    case QEvent::MouseButtonPress:
    case QEvent::MouseMove:
    case QEvent::Wheel:
    case QEvent::KeyPress:
    case QEvent::DragEnter:
    case QEvent::Drop:
    case QEvent::Resize:
        markActivity();
        break;
    default:
        break;
    }
    return QWidget::eventFilter(obj, ev);
}

void Viewport3DView::onTimerTick()
{
    renderFrame();
}

void Viewport3DView::renderFrame()
{
    renderFrameImpl(false);
}

QImage Viewport3DView::renderAndGrabFrame()
{
    return renderFrameImpl(true);
}

QImage Viewport3DView::renderFrameImpl(bool capture)
{
    const int64_t now = QDateTime::currentDateTime().toMSecsSinceEpoch();
    if (start_ms_ == 0) start_ms_ = now;
    if (last_tick_ms_ == 0) last_tick_ms_ = now;

    const auto preferNativeScene=[this] {
        if(auto* voxel=featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId))
            voxel->preferNativeScene(widget_->inputOnly()||(output_&&output_->canDeferCompatibilityScene()));
    };
    preferNativeScene();
    emit beforeFrameTick();
    preferNativeScene();
    FrameTick tick;
    tick.dt_sec = double(now - last_tick_ms_) * 1e-3;
    tick.elapsed_sec = double(now - start_ms_) * 1e-3;
    const double sim_time = ctx_.simulationTime();
    if (std::isfinite(sim_time)) {
        tick.simulation_clock = true;
        tick.elapsed_sec = sim_time;
        tick.dt_sec = std::max(0.0, sim_time - last_sim_time_);
        last_sim_time_ = sim_time;
    }
    tick.frame_index = ++frame_index_;
    last_tick_ms_ = now;

    auto* voxel=featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
    // Publish the authoritative tick before any environment consumer samples UTC.
    if(voxel&&voxel->attached()&&voxel->enabled())voxel->prepareFrame(tick);
    for (auto& f : features_)
        if (f->attached() && f->enabled() && !compatibilityOverlay(f->id())) f->onFrame(ctx_, tick);
    emit frameTick(tick);
    if(output_)output_->setFrameTime(tick.elapsed_sec);
    const auto output=output_?output_->render(capture):Viewport3DOutputFrame{};
    if(widget_->inputOnly()&&!output.ownsPresentation) {
        // An unexposed native viewport is not a request for a second device.
        if(!isVisible()||!width()||!height())return {};
        if(output_&&output_->nativeWindow()&&output_->canDeferCompatibilityScene()&&voxel&&!voxel->snapshot())return {};
        if(!widget_->startCompatibilityRenderer())return {};
        if(auto* earth=featureAs<EarthViewFeature>(EarthView::kId)) {
            earth->enableCompatibility(ctx_);
            publishLegacyMaterial(*earth,material_view_);
        }
        for(auto& f:features_)if(!f->attached())attachFeature(f.get());
        if(voxel)voxel->enableCompatibility();
    }
    if(widget_&&!output.ownsPresentation){
        for(auto& f:features_)
            if(f->attached()&&f->enabled()&&compatibilityOverlay(f->id()))f->onFrame(ctx_,tick);
        voxel=featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
        const auto* sky=featureAs<SkyFeature>(SkyFeature::kId);
        const auto* light=sky ? sky->currentLightingFrame() : nullptr;
        if(voxel) {
            voxel->updateCompatibilityEnvironment(tick);
            voxel->updateDevicePages();
        }
        widget_->setScenePresentation(light?light->atmosphere.exposure:1.f,sim_time);
    }

    QImage image=output.capture;
    if (!output.ownsPresentation&&widget_&&widget_->isReady()) {
        if (capture) image = widget_->grabFrame();
        else widget_->frame();
    }

    // FPS 统计 (500 ms 窗口)。
    if (fps_state_.last_ms == 0) fps_state_.last_ms = now;
    if(!output.ownsPresentation||output.presented)++fps_state_.frames;
    const int64_t delta = now - fps_state_.last_ms;
    if (delta >= 500) {
        fps_state_.fps = double(fps_state_.frames) * 1000.0 / double(delta);
        fps_state_.frames = 0;
        fps_state_.last_ms = now;
        emit fpsUpdated(fps_state_.fps);
    }

    // 按需渲染: 无交互/外部活动超过阈值 → 停帧释放 GPU。
    const bool lightingPending=!output.ownsPresentation&&widget_&&widget_->lightingVisible()&&voxel&&voxel->localLightingRefreshing();
    if (idle_suspend_ && !suspended_ && !lightingPending && !(voxel&&voxel->preparingScene()) &&
        !(output_&&output_->pendingWork()) &&
        now - last_activity_ms_ > idle_ms_) {
        frame_timer_.stop();
        suspended_ = true;
    }
    return image;
}

// ---------------------------------------------------------------------------
// Pass-through (兼容迁移)
// ---------------------------------------------------------------------------
bool Viewport3DView::isReady() const
{
    return widget_ && widget_->isReady();
}

vsg::ref_ptr<vsg::Options> Viewport3DView::options() const
{
    return widget_ ? widget_->options() : nullptr;
}

vsgraysim::render::SceneFrameExecutor* Viewport3DView::viewer() const
{
    return widget_ ? widget_->viewer() : nullptr;
}

vsg::Camera* Viewport3DView::camera() const
{
    return widget_ ? widget_->camera() : nullptr;
}

vsg::Group* Viewport3DView::rootGroup() const
{
    return widget_ ? widget_->rootGroup() : nullptr;
}

void Viewport3DView::resetCamera()
{
    if (widget_) widget_->resetCamera();
}

void Viewport3DView::focusViewOn(const vsg::dvec3& target)
{
    if (!widget_) return;
    auto* cam = widget_->camera();
    if (!cam) return;
    auto* lookAt = dynamic_cast<vsg::LookAt*>(cam->viewMatrix.get());
    if (!lookAt) return;

    // 保留当前视距; 视距过小时给一个合适的默认值。
    const vsg::dvec3 off = lookAt->eye - lookAt->center;
    double dist = vsg::length(off);
    if (dist < 50.0) dist = 90.0;
    // 保留当前视线方向 (退化时取俯视 45° 的斜上方)。
    vsg::dvec3 dir = off;
    if (vsg::length(dir) < 1e-6)
        dir = vsg::normalize(vsg::dvec3(0.45, 0.55, 0.70));
    else
        dir = vsg::normalize(dir);

    lookAt->center = target;
    lookAt->eye    = target + dir * dist;
}

QImage Viewport3DView::grabFrame()
{
    if(output_) {
        auto frame=output_->render(true);
        if(frame.ownsPresentation)return std::move(frame.capture);
    }
    return widget_ ? widget_->grabFrame() : QImage();
}

bool Viewport3DView::mouseRay(const QPoint& pos, vsg::dvec3& origin,
                              vsg::dvec3& dir) const
{
    return widget_ && widget_->mouseRay(pos, origin, dir);
}

// ---------------------------------------------------------------------------
// 拖放 (外来模型资产 → 场景)
// ---------------------------------------------------------------------------
void Viewport3DView::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData() &&
        event->mimeData()->hasFormat("application/x-vsgray-model")) {
        setAcceptDrops(true);
        event->acceptProposedAction();
    } else {
        QWidget::dragEnterEvent(event);
    }
}

void Viewport3DView::dropEvent(QDropEvent* event)
{
    if (event->mimeData() &&
        event->mimeData()->hasFormat("application/x-vsgray-model")) {
        const QString path = QString::fromUtf8(
            event->mimeData()->data("application/x-vsgray-model"));
        if (!path.isEmpty())
            emit modelDrop(path, event->position().toPoint());
        event->acceptProposedAction();
    } else {
        QWidget::dropEvent(event);
    }
}

}} // namespace vsgraysim::viewport3d
