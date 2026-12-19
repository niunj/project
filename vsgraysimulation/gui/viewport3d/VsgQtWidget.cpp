#include "VsgQtWidget.h"
#include <vsgraysim/scene_adapter/GeoNavigation.h>
#include <vsgraysim/render/VulkanPlatform.h>

#include <QApplication>
#include <QGuiApplication>
#include <QShowEvent>
#include <QResizeEvent>
#include <QWindow>
#include <QWidget>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QKeyEvent>
#include <QScopedValueRollback>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <chrono>

#include <vsg/app/Window.h>
#include <vsg/app/RenderGraph.h>
#include <vsg/app/CommandGraph.h>
#include <vsgraysim/render/PreviewUiCommand.h>

#include "ViewportKit.h"

#include <filesystem>
#include <vsg/app/View.h>
#include <vsg/state/ViewDependentState.h>
#include <vsg/app/Camera.h>
#include <vsg/app/ProjectionMatrix.h>
#include <vsg/app/ViewMatrix.h>
#include <vsg/state/ViewportState.h>
#include <vsg/app/CloseHandler.h>
#include <vsg/nodes/Group.h>
#include <vsg/nodes/Layer.h>
#include <vsg/nodes/MatrixTransform.h>
#include <vsg/nodes/StateGroup.h>
#include <vsg/nodes/VertexIndexDraw.h>
#include <vsg/state/DescriptorSet.h>
#include <vsg/state/BindDescriptorSet.h>
#include <vsg/core/Value.h>
#include <vsg/io/Options.h>
#include <vsg/io/read.h>
#include <vsg/utils/ComputeBounds.h>
#include <vsg/vk/Device.h>

// Qt6 platform native interface (for xcb_connection_t* extraction).
#include <qpa/qplatformnativeinterface.h>

// Xcb native handles (only used when the xcb platform plugin is active).
#include <xcb/xcb.h>

// Vulkan Xcb surface extension - used to call vkCreateXcbSurfaceKHR
// directly via the renderer-owned Vulkan instance.
#include <vulkan/vulkan_xcb.h>

namespace vsgraysim { namespace gui {
namespace {
// Borrow only from live Qt windows. A process-static observer could outlive
// the compatibility library allocator during shutdown.
vsg::ref_ptr<vsg::Device> viewportDevice() {
    for(auto* widget:QApplication::allWidgets()) {
        auto* view=qobject_cast<VsgQtWidget*>(widget);
        if(view&&view->window())if(auto device=view->window()->getDevice())return device;
    }
    return {};
}
VkExtent2D drawableExtent(const QWidget& widget) {
    const double scale=widget.devicePixelRatioF();
    return {uint32_t(std::max(1,qRound(widget.width()*scale))),
            uint32_t(std::max(1,qRound(widget.height()*scale)))};
}


}

// ---------------------------------------------------------------------------
// VsgQtWidget
// ---------------------------------------------------------------------------
// Embedding strategy (revised: direct native-window approach)
// ---------------------------------------------------------------------
VsgQtWidget::VsgQtWidget(QWidget* parent)
    : QWidget(parent)
{
    // CRITICAL: force this widget to be a real native window so winId()
    // returns a valid xcb_window_t immediately after show().
    setAttribute(Qt::WA_NativeWindow, true);
    setAttribute(Qt::WA_PaintOnScreen, true);   // we paint via Vulkan, not Qt
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setAutoFillBackground(false);
    setMinimumSize(640, 360);
    setFocusPolicy(Qt::StrongFocus);

    // Note: we do NOT create a QVulkanInstance here.  QVulkanInstance is
    // only useful for QWindow-based Vulkan rendering.  Since we render
    // directly to this QWidget's native xcb_window via a VkSurfaceKHR
    // that we create ourselves (in initVsg()), QVulkanInstance is not
    // needed. The native renderer owns the Vulkan instance and device.

    // Defer VSG init until the native window has been realised (showEvent).
}

VsgQtWidget::~VsgQtWidget() { renderer_.reset(); }

void VsgQtWidget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    // X11 can preserve the native extent across an unmap while the
    // compositor invalidates the previous generation of presentable images.
    // Rebuild on the first visible frame, including a same-size restore.
    if(renderer_&&!renderer_->offscreen())renderer_->requestWindowResize(drawableExtent(*this));
    emit lightingActivityChanged();
    if (!init_attempted_) {
        init_attempted_ = true;
        // 无头冒烟开关: 设置 VSGRAYSIM_NO_VIEWPORT 时跳过 Vulkan 渲染初始化,
        // 3D 视口保持空白, 用于无人值守回归验证仿真核心链路 (不依赖显卡/显示)。
        if (std::getenv("VSGRAYSIM_NO_VIEWPORT")) {
            spdlog::info("VsgQtWidget: VSGRAYSIM_NO_VIEWPORT set - viewport rendering disabled");
            return;
        }
        // Defer a few event-loop ticks so the native window handle is
        // fully realised and has a valid size before we hand it to VSG.
        QTimer::singleShot(50, this, [this]() {
            if(vsg_inited_)return;
            if(!defer_renderer_) {initVsg();return;}
            // The compatibility input adapter owns only CPU state. No VSG viewer,
            // Vulkan device, swapchain, draw graph, shadow maps or upload pool.
            const auto size=drawableExtent(*this);
            input_camera_=vsg::Camera::create(
                vsg::Perspective::create(60.,double(size.width)/std::max(1u,size.height),1.,50000.),
                vsg::LookAt::create(vsg::dvec3(0.,50.,100.),vsg::dvec3{},vsg::dvec3(0.,1.,0.)),
                vsg::ViewportState::create(size));
            input_root_=vsg::Group::create();
            camera_=input_camera_.get();
            root_=input_root_.get();
            options_=vsg::Options::create();
            options_->paths={"models","config","../config","../models"};
            vsg_inited_=true;
            setProperty("renderOutput",QStringLiteral("native_input"));
            emit vsgReady();
        });
    }
}

void VsgQtWidget::hideEvent(QHideEvent* event) {
    QWidget::hideEvent(event);
    emit lightingActivityChanged();
}

void VsgQtWidget::setOffscreenLightingActivity(bool visible,uint32_t priority) {
    if(offscreenLightingVisible_==visible&&offscreenLightingPriority_==priority)return;
    offscreenLightingVisible_=visible;
    offscreenLightingPriority_=priority;
    emit lightingActivityChanged();
}

bool VsgQtWidget::lightingVisible() const {
    return renderer_&&renderer_->offscreen()?offscreenLightingVisible_:isVisible()&&!QWidget::window()->isMinimized();
}

uint32_t VsgQtWidget::lightingPriority() const {
    if(renderer_&&renderer_->offscreen())return offscreenLightingPriority_;
    return isActiveWindow()?2:1;
}

void VsgQtWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if(renderer_)renderer_->requestWindowResize(drawableExtent(*this));
    else if(input_camera_) {
        const auto size=drawableExtent(*this);
        if(auto perspective=input_camera_->projectionMatrix.cast<vsg::Perspective>())
            perspective->aspectRatio=double(size.width)/std::max(1u,size.height);
        input_camera_->viewportState=vsg::ViewportState::create(size);
    }
}

void VsgQtWidget::requestSceneHdr(bool enabled) {
    scene_hdr_requested_=enabled;
    if (renderer_) renderer_->invalidateHistory();
}

bool VsgQtWidget::hdrRequested() const
{
    const auto* setting = std::getenv("VSGRAYSIM_SCENE_HDR");
    return scene_hdr_requested_ && (!setting || std::string_view(setting) == "1");
}

bool VsgQtWidget::startOffscreen(VkExtent2D extent) try
{
    if (renderer_) return renderer_->offscreen();
    init_attempted_ = true;
    renderer_ = std::make_unique<render::VulkanSceneRenderer>(
        render::VulkanSceneRenderer::createOffscreenDevice(), extent, hdrRequested());
    finishRendererSetup();
    return true;
} catch (const vsg::Exception& error) {
    emit initializationFailed(QString::fromStdString(error.message));
    return false;
} catch (const std::exception& error) {
    emit initializationFailed(QString::fromUtf8(error.what()));
    return false;
}

void VsgQtWidget::finishRendererSetup()
{
    const bool upgrade=bool(input_camera_);
    camera_ = renderer_->camera();
    root_ = renderer_->root();
    if(upgrade) {
        camera_->viewMatrix=input_camera_->viewMatrix;
        camera_->projectionMatrix=input_camera_->projectionMatrix;
        root_->addChild(input_root_);
    }
    options_ = vsg::Options::create();
    options_->paths = {"models", "config", "../config", "../models", "../build/models", "build/models"};
    setProperty("sceneHdr", renderer_->hdr());
    setProperty("renderOutput", renderer_->offscreen() ? QStringLiteral("offscreen") : QStringLiteral("window"));
    const auto extent = renderer_->sceneContext()->extent2D();
    spdlog::info("Vulkan viewport initialized ({}x{}, {})",
                 extent.width, extent.height, renderer_->offscreen() ? "offscreen" : "window");
    vsg_inited_ = true;
    render_clock_.start();
    last_present_ms_ = 0;
    if(!upgrade)emit vsgReady();
}

void VsgQtWidget::setScenePresentation(float exposure,double simulationTime) {
    scene_input_.exposure=exposure;
    scene_input_.simulationTime=simulationTime;
}

void VsgQtWidget::setMaterialDiagnostic(bool enabled) {
    if (scene_input_.materialDiagnostic==enabled) return;
    scene_input_.materialDiagnostic=enabled;
    if (renderer_) renderer_->invalidateHistory();
}

bool VsgQtWidget::startCompatibilityRenderer() {
    if(renderer_)return true;
    if(!inputOnly())return false;
    if(initVsg())return true;
    renderer_.reset();
    window_=nullptr;
    camera_=input_camera_.get();
    root_=input_root_.get();
    vsg_inited_=true;
    return false;
}

bool VsgQtWidget::initVsg() try {
    if(renderer_)return true;

    const WId wid=winId();
    if(!wid)throw std::runtime_error("Qt did not expose a native XCB window");
    auto* interface=QGuiApplication::platformNativeInterface();
    auto* connection=interface?static_cast<xcb_connection_t*>(interface->nativeResourceForIntegration("connection")):nullptr;
    if(!connection)throw std::runtime_error("Qt did not expose the XCB connection");
    auto instance=render::VulkanSceneRenderer::windowInstance();
    const auto createSurface=reinterpret_cast<PFN_vkCreateXcbSurfaceKHR>(
        vkGetInstanceProcAddr(instance->vk(),"vkCreateXcbSurfaceKHR"));
    if(!createSurface)throw std::runtime_error("Vulkan XCB surface extension is unavailable");
    VkXcbSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR};
    info.connection=connection;
    info.window=static_cast<xcb_window_t>(wid);
    VkSurfaceKHR handle=VK_NULL_HANDLE;
    const auto result=createSurface(instance->vk(),&info,nullptr,&handle);
    if(result!=VK_SUCCESS)throw vsg::Exception{"create Qt Vulkan surface",result};
    std::shared_ptr<render::VulkanSurface> surface;
    try {
        surface=std::make_shared<render::VulkanSurface>(instance,handle);
    } catch(...) {
        vkDestroySurfaceKHR(instance->vk(),handle,nullptr);
        throw;
    }
    renderer_=std::make_unique<render::VulkanSceneRenderer>(
        std::move(instance),std::move(surface),viewportDevice(),drawableExtent(*this),hdrRequested());
    window_=renderer_->sceneContext();
    if(imgui_enabled_) {
        auto overlay=render::PreviewUiCommand::create(window_,renderer_->graphicsQueueFamily(),
                renderer_->minimumPresentationImages(),ViewportKit::resolveAssetPath("fonts/NotoSansCJKSC.ttf"));
        imgui_=overlay.get();
        renderer_->addOutputOverlay(overlay);
    }
    setUpdatesEnabled(false);
    finishRendererSetup();
    return true;
}catch(const vsg::Exception& error) {
    vsg_inited_=false;const auto message=QString::fromStdString(error.message)+QString(" (VkResult=%1)").arg(int(error.result));
    spdlog::error("VsgQtWidget: initialization failed: {}",message.toStdString());emit initializationFailed(message);return false;
}catch(const std::exception& error) {
    vsg_inited_=false;const auto message=QString::fromUtf8(error.what());
    spdlog::error("VsgQtWidget: initialization failed: {}",error.what());emit initializationFailed(message);return false;
}

void VsgQtWidget::setScene(vsg::ref_ptr<vsg::Node> root) {
    if (!root_) return;
    root_->children.clear();
    if (root) root_->addChild(root);
}

void VsgQtWidget::addToOverlay(vsg::ref_ptr<vsg::Node> node) {
    if (renderer_ && node) renderer_->sceneOverlay()->addChild(node);
}

void VsgQtWidget::addImGuiDraw(const std::function<bool()>& draw)
{
    if(imgui_)imgui_->add(draw);
}

bool VsgQtWidget::frame() { return frameImpl(nullptr); }

void VsgQtWidget::refreshCameraClip() {
    if(!camera_||(!camera_override_&&!orbital_navigation_))return;
    auto* look=dynamic_cast<vsg::LookAt*>(camera_->viewMatrix.get());
    auto* perspective=dynamic_cast<vsg::Perspective*>(camera_->projectionMatrix.get());
    if(!look||!perspective)return;
    const auto clip=simcore::geo::cameraClip({look->eye,look->center,look->up});
    perspective->nearDistance=std::isfinite(near_clip_override_)&&near_clip_override_>0.
        ?near_clip_override_:clip.first;
    perspective->farDistance=clip.second;
}

bool VsgQtWidget::frameImpl(render::FramePixels* capture)
{
    if (!vsg_inited_ || !renderer_ || frame_active_ || (!renderer_->offscreen() && !lightingVisible()))
        return false;
    const auto now = render_clock_.elapsed();
    if (!capture && last_present_ms_ > 0 && now - last_present_ms_ < 16) return true;

    QScopedValueRollback<bool> frameGuard(frame_active_, true);
    try {
        refreshCameraClip();
        const auto serial = renderer_->stats().serial;
        const bool active = renderer_->frame(scene_input_, std::getenv("VSGRAYSIM_BENCHMARK_FENCES"), capture,
                                             [this] { emit beforeSceneRecord(); });
        const auto& stats = renderer_->stats();
        setProperty("graphPreparationMs", stats.graphPreparationMs);
        setProperty("graphPreparationTotalMs", stats.graphPreparationTotalMs);
        setProperty("graphFenceWaitMs", stats.graphFenceWaitMs);
        setProperty("graphCompilationCount", qulonglong(stats.graphCompilations));
        setProperty("swapchainResizeMs", stats.outputResizeMs);
        setProperty("swapchainResizeCount", qulonglong(stats.outputResizes));
        setProperty("readbackAllocationCount", qulonglong(stats.readbackAllocations));
        setProperty("outputAttachments",QVariantMap{
            {"allocated_sets",qulonglong(stats.outputAttachmentSetsAllocated)},
            {"reused_frames",qulonglong(stats.outputAttachmentFramesReused)},
            {"retired_sets",qulonglong(stats.outputAttachmentSetsRetired)},
            {"released_sets",qulonglong(stats.outputAttachmentSetsReleased)},
            {"last_retired_serial",qulonglong(stats.outputAttachmentLastRetiredSerial)},
            {"completed_serial",qulonglong(stats.completedSerial)},
            {"active_bytes",qulonglong(stats.outputAttachmentBytes)},
            {"active_images",stats.outputAttachmentImages}});
        setProperty("readbackCpuMs", stats.readbackCpuMs);
        setProperty("sceneTaaHistory", stats.temporalHistory);
        setProperty("sceneReflectionHistory", stats.reflectionHistory);
        setProperty("opaqueExportGpuMs", stats.opaqueExportGpuMs);
        setProperty("screenReflectionGpuMs", stats.screenReflectionGpuMs);
        setProperty("transparentGpuMs", stats.transparentGpuMs);
        setProperty("objectMotionGpuMs", stats.motionGpuMs);
        setProperty("temporalResolveGpuMs", stats.temporalGpuMs);
        if(render::voxelOpaqueDrawsEnabled()) {
            const auto& opaque=stats.voxelOpaque;
            setProperty("voxelOpaque",QVariantMap{
                {"terrain_objects",opaque.terrainObjects},{"target_objects",opaque.targetObjects},
                {"fallback_objects",opaque.fallbackObjects},{"draws",opaque.draws},{"indirect_draws",opaque.indirectDraws},
                {"recorded_draws",opaque.recordedDraws},
                {"transparent_draws",opaque.transparentDraws},
                {"shadow_draws",opaque.shadowDraws},
                {"state_revision",qulonglong(opaque.revision)},{"content_revision",qulonglong(opaque.contentRevision)},
                {"tick",qulonglong(opaque.tick)}});
        }
        setProperty("frameSlotWaitMs", stats.frameSlotWaitMs);
        setProperty("frameCompletionWaitMs", stats.frameCompletionWaitMs);
        setProperty("retiredSceneResources", qulonglong(stats.retiredResources));
        setProperty("releasedSceneResources", qulonglong(stats.releasedResources));
        setProperty("lightingAttachmentRetirement",QVariantMap{
            {"retired",qulonglong(stats.lightingGenerationsRetired)},
            {"released",qulonglong(stats.lightingGenerationsReleased)},
            {"retired_revision",qulonglong(stats.lastLightingRetiredRevision)},
            {"retired_serial",qulonglong(stats.lastLightingRetiredSerial)},
            {"released_revision",qulonglong(stats.lastLightingReleasedRevision)},
            {"released_serial",qulonglong(stats.lastLightingReleasedSerial)},
            {"completed_serial",qulonglong(stats.completedSerial)}});
        if (stats.serial != serial) {
            setProperty("renderFrameMs", stats.renderMs);
            setProperty("renderFrameFenced", stats.fenced);
            setProperty("renderFrameSerial", qulonglong(stats.serial));
            last_present_ms_ = now;
            static const int dumpAt = [] {
                const auto* value = std::getenv("VSGRAYSIM_DUMP_GRAPH");
                return value ? std::atoi(value) : 0;
            }();
            if (dumpAt > 0 && stats.serial == uint64_t(dumpAt)) debugDumpGraph();
        }
        return active;
    } catch (const vsg::Exception& error) {
        spdlog::error("Vulkan viewport frame failed: {} (VkResult={})", error.message, error.result);
    } catch (const std::exception& error) {
        spdlog::error("Vulkan viewport frame failed: {}", error.what());
    }
    return false;
}

void VsgQtWidget::requestCompile()
{
    if (renderer_) renderer_->requestCompile();
}

// ---------------------------------------------------------------------------
// 场景图调试转储 (VSGRAYSIM_DUMP_GRAPH=<帧号> 触发, 一次性):
// 递归打印节点树; 小型几何 (顶点 ≤ 64) 打印顶点坐标, StateGroup 打印颜色 uniform。
// 用于定位视口中不明绘制来源。
// ---------------------------------------------------------------------------
namespace {
void dumpVsgNode(const vsg::Node* n, int depth, int& budget) {
    if (!n || budget <= 0) return;
    --budget;
    std::string ind(size_t(std::min(depth, 12)) * 2, ' ');
    std::string line = ind + n->className();
    if (const auto* g = dynamic_cast<const vsg::Group*>(n))
        line += " children=" + std::to_string(g->children.size());
    if (const auto* mt = dynamic_cast<const vsg::MatrixTransform*>(n)) {
        const auto& m = mt->matrix;
        line += " t=(" + std::to_string(m(3, 0)) + "," + std::to_string(m(3, 1)) +
                "," + std::to_string(m(3, 2)) + ")";
    }
    if (const auto* vid = dynamic_cast<const vsg::VertexIndexDraw*>(n)) {
        size_t nv = 0;
        const vsg::Data* pos_data = nullptr;
        if (!vid->arrays.empty() && vid->arrays[0] && vid->arrays[0]->data) {
            pos_data = vid->arrays[0]->data.get();
            nv = pos_data->valueCount();
        }
        line += " verts=" + std::to_string(nv);
        spdlog::info("DUMP {}", line);
        if (nv <= 64) {   // 小几何: 打印顶点
            if (const auto* pos = dynamic_cast<const vsg::vec3Array*>(pos_data)) {
                for (size_t i = 0; i < nv && budget > 0; ++i) {
                    const auto& v = (*pos)[i];
                    spdlog::info("DUMP {}   v[{}] = ({:.2f}, {:.2f}, {:.2f})",
                                 ind, i, v.x, v.y, v.z);
                    --budget;
                }
            }
        }
        return;
    }
    spdlog::info("DUMP {}", line);
    if (const auto* sg = dynamic_cast<const vsg::StateGroup*>(n)) {
        for (const auto& sc : sg->stateCommands) {
            const auto* bds = dynamic_cast<const vsg::BindDescriptorSet*>(sc.get());
            if (!bds || !bds->descriptorSet) continue;
            for (const auto& d : bds->descriptorSet->descriptors) {
                if (const auto* v4 = dynamic_cast<const vsg::vec4Value*>(d.get())) {
                    const auto& c = v4->value();
                    spdlog::info("DUMP {}   color=({:.3f}, {:.3f}, {:.3f}, {:.3f})",
                                 ind, c.x, c.y, c.z, c.w);
                    --budget;
                }
            }
        }
    }
    if (const auto* g = dynamic_cast<const vsg::Group*>(n))
        for (const auto& c : g->children) dumpVsgNode(c.get(), depth + 1, budget);
}
} // namespace

void VsgQtWidget::debugDumpGraph() {
    if (!root_) return;
    spdlog::info("DUMP ===== scene graph begin =====");
    int budget = 40000;
    dumpVsgNode(root_, 0, budget);
    spdlog::info("DUMP ===== scene graph end (budget left {}) =====", budget);
}

vsg::ref_ptr<vsg::ImageView> VsgQtWidget::sceneRadiance() const {
    return renderer_?renderer_->sceneRadiance():nullptr;
}

render::SceneFrameImages VsgQtWidget::sceneFrameImages() const {
    return renderer_?renderer_->frameImages():render::SceneFrameImages{};
}

render::FramePlan VsgQtWidget::sceneFramePlan() const {
    return renderer_?renderer_->lastFramePlan():render::FramePlan{};
}


vsg::ref_ptr<vsg::Node> VsgQtWidget::sceneTransparent(vsg::ref_ptr<vsg::Node> node,int bin) const {
    if(!node||!renderer_||!renderer_->hdr())return node;
    auto layer=vsg::Layer::create(bin,0.,std::move(node));
    layer->mask=~vsg::Mask(1);
    return layer;
}

QImage VsgQtWidget::grabFrame()
{
    auto pixels = std::make_unique<render::FramePixels>();
    if (!frameImpl(pixels.get()) || pixels->bytes.empty()) {
        setProperty("frameCaptureStatus", QStringLiteral("Vulkan frame readback unavailable"));
        return {};
    }
    const auto format = pixels->format;
    const bool bgra = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
    const auto extent = pixels->extent;
    auto* storage = pixels.release();
    QImage image(static_cast<const uchar*>(storage->bytes.data()), int(extent.width), int(extent.height),
                 qsizetype(extent.width) * 4, bgra ? QImage::Format_ARGB32 : QImage::Format_RGBA8888,
                 [](void* handle) { delete static_cast<render::FramePixels*>(handle); }, storage);
    setProperty("frameCaptureStatus", QStringLiteral("captured"));
    return image;
}

void VsgQtWidget::setWorkspaceEarth(const simcore::geo::GeoAnchor& anchor, bool globe) {
    const bool changed = !workspace_anchor_ || workspace_globe_ != globe ||
        workspace_anchor_->lat_deg != anchor.lat_deg || workspace_anchor_->lon_deg != anchor.lon_deg ||
        workspace_anchor_->alt_m != anchor.alt_m || workspace_anchor_->heading_deg != anchor.heading_deg;
    workspace_anchor_ = anchor;
    workspace_globe_ = globe;
    if (changed) {
        workspace_camera_ = {};
        applyWorkspaceCamera();
    }
}

bool VsgQtWidget::applyWorkspaceCamera() {
    if (!camera_ || !workspace_anchor_) return false;
    auto look = camera_->viewMatrix.cast<vsg::LookAt>();
    if (!look) return false;
    const auto pose = simcore::geo::workspaceEarthCamera(*workspace_anchor_,workspace_globe_,workspace_camera_);
    look->eye = pose.eye;
    look->center = pose.center;
    look->up = pose.up;
    if (auto perspective = camera_->projectionMatrix.cast<vsg::Perspective>()) {
        const auto clip = simcore::geo::cameraClip(pose);
        perspective->nearDistance = clip.first;
        perspective->farDistance = clip.second;
    }
    return true;
}

void VsgQtWidget::resetCamera() {
    if (!camera_) return;
    auto lookAt0 = dynamic_cast<vsg::LookAt*>(camera_->viewMatrix.get());
    // [临时-天空标定钩子] VSGRAYSIM_SKY_VIEW="方位角,高度角[,视距]" 强制看向该方位。
    if (lookAt0) {
        if (const char* cv = std::getenv("VSGRAYSIM_SKY_VIEW")) {
            double az = 0.0, el = 20.0, dd = 300.0;
            if (sscanf(cv, "%lf,%lf,%lf", &az, &el, &dd) >= 2) {
                const double ar = az * 3.14159265 / 180.0;
                const double er = el * 3.14159265 / 180.0;
                const vsg::dvec3 sd(std::cos(er)*std::sin(ar), std::sin(er),
                                   -std::cos(er)*std::cos(ar));
                lookAt0->center = vsg::dvec3(0.0, 0.0, 0.0);
                lookAt0->eye    = lookAt0->center + sd * dd;
                lookAt0->up     = vsg::dvec3(0.0, 1.0, 0.0);
                spdlog::info("[SKY_CALIB] camera -> az={} el={}", az, el);
                return;
            }
        }
    }
    workspace_camera_ = {};
    if (applyWorkspaceCamera()) return;
    // 地球底座 (rocky_map) 自定义相机: 命中则跳过局部包围盒自适应。
    if (camera_override_ && camera_override_(camera_)) return;
    auto lookAt = dynamic_cast<vsg::LookAt*>(camera_->viewMatrix.get());
    if (!lookAt) return;

    // 自适应场景包围盒: 以场景中心为注视点, 视距按包围球半径取值
    // (60° 视场下 dist = r / tan(30°) ≈ 1.73r, 取 2.2r 留边距), 大小场景
    // 均能一屏收全 —— 不再依赖为 1000m 地形硬编码的固定观察位。
    vsg::dvec3 target(0.0, 0.0, 0.0);
    double     dist   = 1000.0;   // 空场景兜底 (与旧默认观感一致)
    double     radius = 500.0;    // 兜底包围球半径
    if (root_ && !root_->children.empty()) {
        try {
            vsg::ComputeBounds cb;
            root_->accept(cb);
            const vsg::dvec3 mn(cb.bounds.min), mx(cb.bounds.max);
            const bool finite =
                std::isfinite(mn.x) && std::isfinite(mn.y) && std::isfinite(mn.z) &&
                std::isfinite(mx.x) && std::isfinite(mx.y) && std::isfinite(mx.z);
            if (finite) {
                target = (mn + mx) * 0.5;
                const double r = vsg::length(mx - target);
                // 半径异常 (非有限坐标/超大值, 如未初始化顶点) 时保持兜底。
                if (r > 1e-3 && r < 1e7) radius = r;
            }
            dist = radius * 2.2;
            spdlog::info("VsgQtWidget: resetCamera bounds=({:.1f},{:.1f},{:.1f})..({:.1f},{:.1f},{:.1f}) target=({:.1f},{:.1f},{:.1f}) dist={:.1f}",
                         mn.x, mn.y, mn.z, mx.x, mx.y, mx.z, target.x, target.y, target.z, dist);
        } catch (const std::exception& e) {
            spdlog::warn("VsgQtWidget: ComputeBounds failed: {}", e.what());
        }
    }
    // 自适应近/远平面: far 必须覆盖 dist + 包围球半径, 否则超大场景
    // (如 55km 城市模型) 会整体落在 far 之外 —— 场景打开一片空白,
    // 缩放后才可见。near 随视距缩放, 保证近处细节与深度精度。
    if (auto persp = dynamic_cast<vsg::Perspective*>(camera_->projectionMatrix.get())) {
        persp->farDistance  = std::clamp(dist + radius * 1.6, 20000.0, 500000.0);
        persp->nearDistance = std::clamp(dist * 0.002, 0.1, 5.0);
    }
    // 观察方向保持原俯视角 (约 35°): (0, 0.6, 0.8) 单位化。
    const vsg::dvec3 dir = vsg::normalize(vsg::dvec3(0.0, 0.6, 0.8));
    lookAt->eye    = target + dir * dist;
    lookAt->center = target;
    lookAt->up     = vsg::dvec3(0.0, 1.0, 0.0);
}

// ---------------------------------------------------------------------------
// Qt mouse/keyboard event handling (Blender-style camera navigation)
// ---------------------------------------------------------------------------
// All navigation (orbit/pan/zoom) is implemented directly on the LookAt
// matrix in mouseMoveEvent/wheelEvent; no VSG event handlers are involved.
//
// When terrain brush editing is active (`brush_drag_active_`), left-drag
// is redirected to the host's edit callback (world-space ray) instead of
// rotating the camera.
// ---------------------------------------------------------------------------

bool VsgQtWidget::mouseRay(const QPoint& pos, vsg::dvec3& origin,
                           vsg::dvec3& dir) const
{
    if (!camera_ || !camera_->viewMatrix || !camera_->projectionMatrix)
        return false;
    const bool externalExtent=!interaction_extent_.isEmpty();
    const QSize extent=externalExtent?interaction_extent_:size();
    if(extent.isEmpty())return false;

    const double ndc_x=2.*double(pos.x())/extent.width()-1.;
    const double ndc_y=2.*double(pos.y())/extent.height()-1.;
    auto inv_proj=camera_->projectionMatrix->inverse();
    if(externalExtent)if(const auto* perspective=dynamic_cast<const vsg::Perspective*>(camera_->projectionMatrix.get()))
        inv_proj=vsg::inverse(vsg::perspective(vsg::radians(perspective->fieldOfViewY),
            double(extent.width())/extent.height(),perspective->nearDistance,perspective->farDistance));
    const vsg::dmat4 inv_view = camera_->viewMatrix->inverse();

    // Vulkan uses downwards window Y and reverse depth (near 1, far 0).
    const vsg::dvec4 pn=inv_proj*vsg::dvec4(ndc_x,ndc_y,1.,1.);
    const vsg::dvec4 pf=inv_proj*vsg::dvec4(ndc_x,ndc_y,0.,1.);
    if (std::abs(pn.w) < 1e-12 || std::abs(pf.w) < 1e-12) return false;

    const vsg::dvec3 wn(pn.x / pn.w, pn.y / pn.w, pn.z / pn.w);
    const vsg::dvec3 wf(pf.x / pf.w, pf.y / pf.w, pf.z / pf.w);

    const vsg::dvec4 o = inv_view * vsg::dvec4(wn, 1.0);
    const vsg::dvec4 f = inv_view * vsg::dvec4(wf, 1.0);
    if (std::abs(o.w) < 1e-12 || std::abs(f.w) < 1e-12) return false;

    origin = vsg::dvec3(o.x / o.w, o.y / o.w, o.z / o.w);
    const vsg::dvec3 far_pt(f.x / f.w, f.y / f.w, f.z / f.w);
    dir = far_pt - origin;
    const double len = std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
    if (len < 1e-12) return false;
    dir /= len;
    return true;
}

void VsgQtWidget::mousePressEvent(QMouseEvent* event) {
    last_mouse_pos_    = event->pos();
    last_mouse_button_ = event->button();
    drag_modifiers_    = event->modifiers();

    // Analysis pick tool (two-point analyses): left-press reports one ray.
    // Takes precedence over brush editing on the left button.
    if (pick_mode_active_ && event->button() == Qt::LeftButton && pick_ray_cb_) {
        vsg::dvec3 origin, dir;
        if (mouseRay(event->pos(), origin, dir)) pick_ray_cb_(origin, dir);
        event->accept();
        return;
    }

    // Host tool (terrain brush / scene placement): left-press ray-casts.
    if (brush_drag_active_ && event->button() == Qt::LeftButton && edit_ray_cb_) {
        emit brushDragStarted();
        vsg::dvec3 origin, dir;
        if (mouseRay(event->pos(), origin, dir)) edit_ray_cb_(origin, dir);
        event->accept();
        return;
    }

    if (!camera_) return;

    // Accept the event to receive subsequent mouse move events
    event->accept();
}

void VsgQtWidget::mouseReleaseEvent(QMouseEvent* event) {
    cancelPointerInteraction();
    event->accept();
}

void VsgQtWidget::cancelPointerInteraction() {
    last_mouse_button_=Qt::NoButton;
    drag_modifiers_=Qt::NoModifier;
}

// ---------------------------------------------------------------------------
// Blender-style camera navigation
// ---------------------------------------------------------------------------
namespace {

/// Orbit the eye around `center` using azimuth/elevation spherical coords.
void orbitLookAt(vsg::LookAt* lookAt, double d_azimuth, double d_elevation, bool geographic)
{
    if (geographic) {
        const auto pose = simcore::geo::orbitCamera({lookAt->eye,lookAt->center,lookAt->up},d_azimuth,d_elevation);
        lookAt->eye=pose.eye;lookAt->center=pose.center;lookAt->up=pose.up;
        return;
    }
    const vsg::dvec3 offset = lookAt->eye - lookAt->center;
    const double dist = vsg::length(offset);
    if (dist < 1e-6) return;
    double azimuth   = std::atan2(offset.x, offset.z);
    double elevation = std::asin(std::clamp(offset.y / dist, -1.0, 1.0));
    azimuth  += d_azimuth;
    elevation = std::clamp(elevation + d_elevation, -1.54, 1.54);
    const double ce = std::cos(elevation);
    lookAt->eye = lookAt->center +
        dist * vsg::dvec3(ce * std::sin(azimuth), std::sin(elevation),
                          ce * std::cos(azimuth));
}

/// Pan eye+center along the camera's screen-plane axes.
void panLookAt(vsg::LookAt* lookAt, double dx_px, double dy_px, bool geographic)
{
    if (geographic) {
        const double scale=vsg::length(lookAt->center-lookAt->eye)*.0016;
        const auto pose=simcore::geo::panCamera({lookAt->eye,lookAt->center,lookAt->up},-dx_px*scale,dy_px*scale);
        lookAt->eye=pose.eye;lookAt->center=pose.center;lookAt->up=pose.up;
        return;
    }
    const vsg::dvec3 fwd = vsg::normalize(lookAt->center - lookAt->eye);
    vsg::dvec3 right     = vsg::cross(fwd, lookAt->up);
    if (vsg::length(right) < 1e-9) right = vsg::dvec3(1.0, 0.0, 0.0);
    right = vsg::normalize(right);
    const vsg::dvec3 up = vsg::normalize(vsg::cross(right, fwd));
    // Blender-like feel: pan speed grows with distance to the pivot.
    const double dist = vsg::length(lookAt->center - lookAt->eye);
    const double s    = dist * 0.0016;
    const vsg::dvec3 shift = right * (-dx_px * s) + up * (dy_px * s);
    lookAt->eye    += shift;
    lookAt->center += shift;
}

/// 当前投影 far 平面距离 (缩放上限与之对齐, resetCamera 会自适应调整 far)。
double projectionFar(vsg::Camera* cam)
{
    if (cam)
        if (auto persp = dynamic_cast<vsg::Perspective*>(cam->projectionMatrix.get()))
            return persp->farDistance;
    return 50000.0;
}

/// Dolly the eye toward/away from the center by a multiplicative factor.
void zoomLookAt(vsg::LookAt* lookAt, double factor, double max_dist)
{
    const vsg::dvec3 dir = lookAt->center - lookAt->eye;
    double dist = vsg::length(dir);
    if (dist < 1e-6) return;
    // 缩放范围与投影 near/far 对齐: 上限取 far*0.9 (>= near 最小 1.0),
    // 避免放大过近时地形被 near 平面裁剪、拉远过甚时被 far 平面裁剪。
    dist = std::clamp(dist * factor, 1.0, std::max(1000.0, max_dist * 0.9));
    lookAt->eye = lookAt->center - vsg::normalize(dir) * dist;
}

} // anonymous namespace

void VsgQtWidget::mouseMoveEvent(QMouseEvent* event) {
    // Analysis pick tool active: picks are click-based; swallow left-drags
    // so they neither brush the terrain nor orbit the camera.
    if (pick_mode_active_ && last_mouse_button_ == Qt::LeftButton) {
        event->accept();
        return;
    }

    // Host tool drag (brush / placement): forward every move while held.
    if (brush_drag_active_ && last_mouse_button_ == Qt::LeftButton &&
        edit_ray_cb_) {
        vsg::dvec3 origin, dir;
        if (mouseRay(event->pos(), origin, dir)) edit_ray_cb_(origin, dir);
        event->accept();
        return;
    }

    if (!camera_) return;
    if (last_mouse_button_ == Qt::NoButton) return;

    const QPoint delta = event->pos() - last_mouse_pos_;
    last_mouse_pos_    = event->pos();

    auto lookAt = dynamic_cast<vsg::LookAt*>(camera_->viewMatrix.get());
    if (!lookAt) return;

    const bool ctrl  = drag_modifiers_ & Qt::ControlModifier;
    const bool shift = drag_modifiers_ & Qt::ShiftModifier;
    if (workspace_anchor_) {
        if (last_mouse_button_ == Qt::RightButton)
            workspace_camera_.dolly(std::exp(delta.y() * simcore::geo::EarthNavigation::dollyPerPixel));
        else if (shift || (ctrl && last_mouse_button_ == Qt::LeftButton))
            workspace_camera_.pan(delta.x(),delta.y());
        else workspace_camera_.orbit(delta.x(),delta.y());
        applyWorkspaceCamera();
        event->accept();
        return;
    }

    // Middle drag: orbit; Shift+middle drag: pan (Blender convention).
    if (last_mouse_button_ == Qt::MiddleButton) {
        if (shift) {
            panLookAt(lookAt, delta.x(), delta.y(), bool(camera_override_));
        } else {
            orbitLookAt(lookAt, double(delta.x()) * 0.008,
                                double(delta.y()) * 0.008, bool(camera_override_));
        }
    }
    // Left drag: orbit; Ctrl+left (或 Shift+left) drag: pan. 仅在无宿主工具
    // (笔刷/拾取/摆放) 占用左键时生效 —— 那些工具已在上方分支被消耗。
    else if (last_mouse_button_ == Qt::LeftButton) {
        if (ctrl || shift) {
            panLookAt(lookAt, delta.x(), delta.y(), bool(camera_override_));
        } else {
            orbitLookAt(lookAt, double(delta.x()) * 0.008,
                                double(delta.y()) * 0.008, bool(camera_override_));
        }
    }
    // Right drag: vertical = zoom (kept for convenience).
    else if (last_mouse_button_ == Qt::RightButton) {
        zoomLookAt(lookAt, 1.0 + delta.y() * 0.0035, projectionFar(camera_));
    }

    event->accept();
}

void VsgQtWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    // Double-click resets the camera (same as resetCamera())
    resetCamera();
    event->accept();
}

void VsgQtWidget::wheelEvent(QWheelEvent* event) {
    if (!camera_) return;

    auto lookAt = dynamic_cast<vsg::LookAt*>(camera_->viewMatrix.get());
    if (!lookAt) return;

    // Blender-style wheel zoom: exponential dolly, 15° per notch.
    const double steps = double(event->angleDelta().y()) / 120.0;
    if (workspace_anchor_) {
        workspace_camera_.dolly(std::pow(simcore::geo::EarthNavigation::zoomPerNotch,steps));
        applyWorkspaceCamera();
        event->accept();
        return;
    }
    zoomLookAt(lookAt, std::pow(0.82, steps), projectionFar(camera_));

    event->accept();
}

void VsgQtWidget::keyPressEvent(QKeyEvent* event) {
    if (workspace_anchor_) {
        switch (event->key()) {
            case Qt::Key_Left: workspace_camera_.orbit(-12,0); break;
            case Qt::Key_Right: workspace_camera_.orbit(12,0); break;
            case Qt::Key_Up: workspace_camera_.orbit(0,12); break;
            case Qt::Key_Down: workspace_camera_.orbit(0,-12); break;
            case Qt::Key_Plus: case Qt::Key_Equal: workspace_camera_.dolly(simcore::geo::EarthNavigation::zoomPerNotch); break;
            case Qt::Key_Minus: workspace_camera_.dolly(1. / simcore::geo::EarthNavigation::zoomPerNotch); break;
            default: QWidget::keyPressEvent(event); return;
        }
        applyWorkspaceCamera();
        event->accept();
        return;
    }
    if(orbital_navigation_ && camera_ && event->modifiers()==Qt::NoModifier) {
        if(event->key()==Qt::Key_End) {resetCamera();event->accept();return;}
        if(event->key()==Qt::Key_Home) {
            if(auto look=dynamic_cast<vsg::LookAt*>(camera_->viewMatrix.get())) {
                const auto geo=simcore::geo::ecefToGeodetic(look->center.x,look->center.y,look->center.z);
                simcore::geo::GeoAnchor focus{geo.x,geo.y,geo.z,0.};
                const auto pose=simcore::geo::initialCamera(focus,15000000.);
                look->eye=pose.eye;look->center=pose.center;look->up=pose.up;
                event->accept();return;
            }
        }
    }
    QWidget::keyPressEvent(event);
}

void VsgQtWidget::keyReleaseEvent(QKeyEvent* event) {
    QWidget::keyReleaseEvent(event);
}

}} // namespace vsgraysim::gui
