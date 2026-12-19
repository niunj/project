#pragma once
#include <vsgraysim/render/SceneFrameExecutor.h>
/// @file VsgQtWidget.h
/// @brief Qt surface and input host for native voxel output and legacy draw nodes.
/// The engine owns queue scheduling, frame fences and swapchain presentation.
/// Qt owns the platform window and forwards input to the feature stack.

// IMPORTANT: include Vulkan *before* any Qt header that pulls in
// qvulkaninstance.h, because Qt's header defines VK_NO_PROTOTYPES which
// suppresses the Vulkan function prototypes and breaks VSG's headers
// (which use vkGetInstanceProcAddr / vkGetDeviceProcAddr directly).
#include <vulkan/vulkan.h>

#include <QWidget>
#include <QPoint>
#include <QSize>
#include <QImage>
#include <QElapsedTimer>
#include <functional>
#include <memory>

#include <vsg/core/ref_ptr.h>
#include <vsg/app/Window.h>
#include <vsg/app/Camera.h>
#include <vsg/app/View.h>
#include <vsg/nodes/Group.h>
#include <vsg/maths/vec3.h>
#include <vsgraysim/scene_adapter/GeoNavigation.h>
#include <vsgraysim/render/VulkanSceneRenderer.h>
#include <optional>

namespace vsg { class Node; class Options; }
namespace vsgraysim::render { class PreviewUiCommand; }

namespace vsgraysim { namespace gui {

class VsgQtWidget : public QWidget {
    Q_OBJECT
public:
    explicit VsgQtWidget(QWidget* parent = nullptr);
    ~VsgQtWidget() override;

    /// Set the scene root rendered into this widget.
    void setScene(vsg::ref_ptr<vsg::Node> root);

    /// Replace the underlying root group (used when adding many models
    /// incrementally without rebuilding the whole scene).
    vsg::Group* rootGroup() const { return root_; }
    /// Compute/transfer commands outside all render passes.
    vsg::Group* preRenderRoot() const { return renderer_ ? renderer_->preRender() : nullptr; }
    vsg::Group* environmentCompute() const { return renderer_ ? renderer_->environmentCompute() : nullptr; }
    vsg::Group* localLightingPass() const { return renderer_ ? renderer_->localLightingPass() : nullptr; }
    render::VoxelSceneResources* voxelSceneResources() const { return renderer_ ? &renderer_->voxelSceneResources() : nullptr; }
    bool supportsClusteredDraws() const { return renderer_ && renderer_->supportsClusteredDraws(); }
    void retireSceneResource(vsg::ref_ptr<vsg::Object> resource) { if(renderer_)renderer_->retireSceneResource(std::move(resource)); }
    void retireLightingResource(vsg::ref_ptr<vsg::Object> resource,uint64_t revision) {
        if(renderer_)renderer_->retireLightingResource(std::move(resource),revision);
    }

    /// Add a node to the screen-space overlay group (above the 3D scene).
    void addToOverlay(vsg::ref_ptr<vsg::Node> node);

    /// In-viewport ImGui overlay (Vulkan, rendered after the 3D scene).
    /// Registers a per-frame draw callback that calls Dear ImGui functions.
    /// Safe to call before the widget is ready (no-op then).
    void addImGuiDraw(const std::function<bool()>& draw);
    bool imGuiReady() const { return imgui_ != nullptr; }
    // Qt Earth panels do not need a global ImGui backend in every viewport.
    void setImGuiEnabled(bool on) { if(!vsg_inited_)imgui_enabled_=on; }

    /// VSG options (for search paths).
    vsg::ref_ptr<vsg::Options> options() const { return options_; }

    /// Queue a scene compile on the next render tick instead of compiling
    /// immediately on the GUI thread. This avoids blocking the UI while scene
    /// updates are being prepared.
    void requestCompile();

    /// Render one frame. Returns false when the output
    /// is no longer active (e.g. lost device).
    bool frame();

    /// Capture the resolved Vulkan color image before presentation.
    /// Returns a null image when the widget is not ready/visible.
    QImage grabFrame();
    vsg::ref_ptr<vsg::ImageView> sceneRadiance() const;
    render::SceneFrameImages sceneFrameImages() const;
    render::FramePlan sceneFramePlan() const;
    vsg::ref_ptr<vsg::Node> sceneTransparent(vsg::ref_ptr<vsg::Node>,int bin) const;
    bool startOffscreen(VkExtent2D extent);
    void setOffscreenLightingActivity(bool visible,uint32_t priority);
    bool lightingVisible() const;
    uint32_t lightingPriority() const;
    void pollCompletedFrames() {if(renderer_)renderer_->pollCompletedFrames();}
    void invalidateSceneHistory() {if(renderer_)renderer_->invalidateHistory();}

    /// Reset the camera to a default observer pose.
    void resetCamera();
    void setOrbitalNavigation(bool enabled) { orbital_navigation_=enabled; }
    void setWorkspaceEarth(const simcore::geo::GeoAnchor& anchor, bool globe);
    void clearWorkspaceEarth() { workspace_anchor_.reset(); }

    /// 相机姿态覆盖回调 (由 rocky_map 等地球特性安装)。
    /// resetCamera() 开头调用; 返回 true 表示已自定义相机(跳过自动包围盒适配),
    /// 返回 false 则走默认局部场景自适应逻辑。
    using CameraOverride = std::function<bool(vsg::Camera*)>;
    void setCameraOverride(CameraOverride cb) { camera_override_ = std::move(cb); }
    /// A display feature may need close geometry (e.g. a pilot's instrument
    /// panel) while retaining the globe's automatic far clip. Zero restores
    /// automatic near clipping. This affects projection only.
    void setNearClipOverride(double distance) { near_clip_override_ = distance; }
    /// 调试: 打印场景图结构摘要 (VSGRAYSIM_DUMP_GRAPH=<帧号> 时 frame() 自动触发)。
    void debugDumpGraph();

    /// Accessors for downstream objects that need to push updates.
    vsg::Window*  window()  const { return renderer_ ? renderer_->sceneContext() : window_.get(); }
    vsgraysim::render::SceneFrameExecutor*  viewer()  const { return renderer_ ? renderer_->viewer() : nullptr; }
    vsg::Camera*  camera()  const { return camera_;  }
    vsg::View*    view()    const { return renderer_ ? renderer_->view() : nullptr; }

    // ------------------------------------------------------------------
    // Terrain brush editing: when enabled, left-drag is redirected from
    // camera navigation to `edit_ray_cb_`(world ray origin, direction).
    // The host application performs its own height-field picking.
    // ------------------------------------------------------------------
    using EditRayCallback = std::function<void(const vsg::dvec3& origin,
                                               const vsg::dvec3& dir)>;
    /// World-space ray under the mouse cursor (unprojected through the
    /// camera).  Returns false if no camera/valid viewport yet.
    bool mouseRay(const QPoint& pos, vsg::dvec3& origin, vsg::dvec3& dir) const;
    void refreshCameraClip();
    void setInteractionExtent(QSize extent={}) { interaction_extent_=extent; }
    QSize interactionExtent() const { return interaction_extent_.isEmpty()?size():interaction_extent_; }
    void cancelPointerInteraction();
    void setEditRayCallback(EditRayCallback cb) { edit_ray_cb_ = std::move(cb); }
    void setBrushDragActive(bool on) { brush_drag_active_ = on; }
    bool brushDragActive() const { return brush_drag_active_; }

    // ------------------------------------------------------------------
    // Terrain analysis pick mode: when enabled, left-clicks (press only,
    // no drag semantics) are redirected to `pick_ray_cb_` as a world ray.
    // Used by two-point analyses (line-of-sight / profile / distance).
    // Pick mode takes precedence over brush drag on the left button.
    // ------------------------------------------------------------------
    using PickRayCallback = std::function<void(const vsg::dvec3& origin,
                                               const vsg::dvec3& dir)>;
    void setPickRayCallback(PickRayCallback cb) { pick_ray_cb_ = std::move(cb); }
    void setPickModeActive(bool on) { pick_mode_active_ = on; }
    bool pickModeActive() const { return pick_mode_active_; }

    bool isReady() const { return vsg_inited_; }
    // Native windows need navigation and picking before any legacy presentation.
    void deferCompatibilityRenderer(bool on) {defer_renderer_=on;}
    bool startCompatibilityRenderer();
    bool inputOnly() const {return vsg_inited_&&!renderer_;}
    void requestSceneHdr(bool enabled);
    void setScenePresentation(float exposure,double simulationTime);
    void setMaterialDiagnostic(bool enabled);

signals:
    /// Emitted after the output and window are first initialised.
    void vsgReady();
    void initializationFailed(const QString& message);
    /// Runs on the viewport thread with the final camera for this submission.
    void beforeSceneRecord();
    void lightingActivityChanged();
    void lightingResidencyChanged();
    void devicePagesChanged();
    /// Emitted when a brush stroke begins (left-press while brush active).
    void brushDragStarted();

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    // With WA_PaintOnScreen set, Qt will not paint the widget background.
    // VSG paints directly to the native window, so paintEvent is a no-op.
    QPaintEngine* paintEngine() const override {return nullptr;}
    void paintEvent(QPaintEvent*) override {}

    // Qt mouse/keyboard event handling (Blender-style camera navigation
    // implemented internally; no VSG event handlers involved).
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;

private:
    bool offscreenLightingVisible_=true;
    uint32_t offscreenLightingPriority_=1;
    bool initVsg();
    void finishRendererSetup();
    bool frameImpl(render::FramePixels*);
    bool hdrRequested() const;
    bool applyWorkspaceCamera();
    std::optional<simcore::geo::GeoAnchor> workspace_anchor_;
    simcore::geo::EarthNavigation workspace_camera_;
    bool workspace_globe_ = false;
    bool orbital_navigation_ = false;
    std::unique_ptr<render::VulkanSceneRenderer> renderer_;
    bool scene_hdr_requested_=false;
    render::FrameInput scene_input_;

    // Note: VSG creates its own vsg::Instance / VkInstance in initVsg();
    // we do not use QVulkanInstance for the direct native-window approach.
    vsg::ref_ptr<vsg::Window>     window_;
    vsg::Camera* camera_ = nullptr;
    vsg::Group* root_ = nullptr;
    vsg::ref_ptr<vsg::Options>   options_;
    render::PreviewUiCommand* imgui_=nullptr; // Owned by the render graph overlay.
    bool imgui_enabled_=true;

    vsg::ref_ptr<vsg::Camera> input_camera_;
    vsg::ref_ptr<vsg::Group> input_root_;
    bool defer_renderer_=false;
    bool                          vsg_inited_ = false;
    bool                          init_attempted_ = false;
    bool                          frame_active_ = false;
    int64_t                       last_present_ms_ = 0;
    QElapsedTimer                 render_clock_;

    // Mouse interaction state (Blender-style navigation):
    //   left-drag          orbit around the look-at center (default view)
    //   shift+left-drag    pan the view
    //   middle-drag        orbit (kept), shift+middle-drag pan
    //   right-drag / wheel dolly zoom toward/away from the center
    //   left (when a host tool such as brush/pick/placement is active)
    //                     consumed by that tool instead of orbiting
    QPoint                        last_mouse_pos_;
    QSize                         interaction_extent_;
    Qt::MouseButton               last_mouse_button_ = Qt::NoButton;
    Qt::KeyboardModifiers         drag_modifiers_    = Qt::NoModifier;
    bool                          brush_drag_active_ = false;
    EditRayCallback               edit_ray_cb_;
    bool                          pick_mode_active_ = false;
    PickRayCallback               pick_ray_cb_;

    CameraOverride                camera_override_;   ///< 地球相机覆盖 (rocky_map)
    double near_clip_override_ = 0.0;
};

}} // namespace vsgraysim::gui
