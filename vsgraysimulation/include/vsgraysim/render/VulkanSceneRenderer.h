#pragma once
#include <vsgraysim/render/SceneFrameExecutor.h>

#include <vsgraysim/render/FrameGraph.h>
#include <vsgraysim/render/VoxelOpaqueDraw.h>
#include <vsg/core/ref_ptr.h>
#include <vsg/maths/mat4.h>
#include <vsg/nodes/VertexIndexDraw.h>
#include <vsg/state/ImageView.h>
#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace vsg {
class ImageView;
class Camera;
class Device;
class Group;
class Node;
class Object;
class View;

class Window;
class VertexIndexDraw;
}

namespace vsgraysim::render {
class VulkanInstance;
class VulkanSurface;

class VoxelSceneResources;

struct MotionInstance {
    std::string objectId;
    uint64_t geometryRevision = 0;
    vsg::dmat4 worldTransform;
    vsg::ref_ptr<vsg::VertexIndexDraw> geometry;
    bool moves = false;
};

/// Images for the current extent. Callers reacquire them after a resize.
/// Opaque depth is D32 reverse Z, the pyramid stores nearest depth (max).
/// Motion stores previous minus current UV, previous reverse Z and validity.
/// The submitted FramePlan identifies the most recently written history slot.
struct SceneFrameImages {
    VkExtent2D extent{};
    vsg::ref_ptr<vsg::ImageView> opaqueColor, opaqueDepth, depthPyramid;
    vsg::ref_ptr<vsg::ImageView> sceneColor, sceneDepth, motion, historyWeight;
    std::array<vsg::ref_ptr<vsg::ImageView>,2> history;
    // Present only after a wet pass. Geometry packs hit UV, hit depth and
    // receiver depth. Negative receiver depth marks a contributing history.
    vsg::ref_ptr<vsg::ImageView> reflectionRadiance, reflectionGeometry;
    vsg::dmat4 worldToRasterClip, previousWorldToHistoryClip;
};

struct FramePixels {
    VkExtent2D extent{};
    VkFormat format = VK_FORMAT_UNDEFINED;
    std::vector<unsigned char> bytes;
};

struct ShadowAttachmentUsage {
    uint64_t liveBytes = 0, peakBytes = 0;
    uint64_t allocatedAtlases = 0, releasedAtlases = 0, liveAtlases = 0;
};

ShadowAttachmentUsage shadowAttachmentUsage(vsg::Device&);

struct FrameStats {
    uint64_t serial = 0;
    uint64_t graphCompilations = 0;
    uint64_t outputResizes = 0;
    uint64_t readbackAllocations = 0;
    uint64_t outputAttachmentSetsAllocated = 0, outputAttachmentFramesReused = 0;
    uint64_t outputAttachmentSetsRetired = 0, outputAttachmentSetsReleased = 0;
    uint64_t outputAttachmentLastRetiredSerial = 0, outputAttachmentBytes = 0;
    uint32_t outputAttachmentImages = 0;
    uint64_t lightingGenerationsRetired=0, lightingGenerationsReleased=0;
    uint64_t lastLightingRetiredRevision=0,lastLightingRetiredSerial=0;
    uint64_t lastLightingReleasedRevision=0,lastLightingReleasedSerial=0;
    double graphPreparationMs = 0.;
    double graphPreparationTotalMs = 0.;
    double graphFenceWaitMs = 0.;
    double outputResizeMs = 0.;
    double renderMs = 0.;
    double readbackCpuMs = 0.;
    double opaqueExportGpuMs = 0., motionGpuMs = 0., temporalGpuMs = 0.;
    double screenReflectionGpuMs = 0., transparentGpuMs = 0.;
    double frameSlotWaitMs = 0., frameCompletionWaitMs = 0.;
    uint64_t retiredResources = 0, releasedResources = 0, completedSerial = 0;
    bool fenced = false;
    bool temporalHistory = false;
    bool reflectionHistory = false;
    VoxelOpaqueStats voxelOpaque;
};

/// One render domain per camera. The window constructor presents to a
/// swapchain; the device constructor renders into a transfer-readable image.
/// Scene updates and frame submission are serialized by the host.
class VulkanSceneRenderer {
public:
    VulkanSceneRenderer(std::shared_ptr<VulkanInstance>,std::shared_ptr<VulkanSurface>,
                        vsg::ref_ptr<vsg::Device> sharedDevice,VkExtent2D extent,bool hdr);
    VulkanSceneRenderer(vsg::ref_ptr<vsg::Device> device, VkExtent2D extent, bool hdr);
    ~VulkanSceneRenderer();

    bool frame(const FrameInput&, bool wait, FramePixels* capture = nullptr,
               const std::function<void()>& beforeRecord = {});
    void requestCompile();
    void requestWindowResize(VkExtent2D requested={});
    void invalidateHistory();
    void pollCompletedFrames();
    void addOutputOverlay(vsg::ref_ptr<vsg::Node>);
    void retireSceneResource(vsg::ref_ptr<vsg::Object>);
    void retireLightingResource(vsg::ref_ptr<vsg::Object>,uint64_t contentRevision);

    SceneFrameExecutor* viewer() const;
    vsg::Camera* camera() const;
    vsg::View* view() const;
    vsg::Group* root() const;
    vsg::Group* sceneOverlay() const;
    vsg::Group* preRender() const;
    vsg::Group* environmentCompute() const;
    vsg::Group* localLightingPass() const;
    VoxelSceneResources& voxelSceneResources();
    /// Device and extent lookup for scene features that use the VSG Window API.
    vsg::Window* sceneContext() const;
    uint32_t graphicsQueueFamily() const;
    uint32_t minimumPresentationImages() const;
    static std::shared_ptr<VulkanInstance> windowInstance();
    bool offscreen() const;
    bool hdr() const;
    // The linear scene attachment is shader-readable after a completed frame.
    vsg::ref_ptr<vsg::ImageView> sceneRadiance() const;
    SceneFrameImages frameImages() const;
    bool supportsClusteredDraws() const;
    const FrameStats& stats() const;
    const FramePlan& lastFramePlan() const;

    static vsg::ref_ptr<vsg::Device> createOffscreenDevice();

private:
    friend class VoxelSceneResources;
    void clearMotionInstances();
    void retireMotionGeometry(std::span<const vsg::ref_ptr<vsg::VertexIndexDraw>>);
    void setVoxelOpaqueScene(VoxelOpaqueScene);
    struct Impl;
    std::unique_ptr<Impl> state_;
};

void waitForSceneDraws(SceneFrameExecutor&);

}
