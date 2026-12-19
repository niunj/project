#pragma once
#include <vsgraysim/render/SceneFrameExecutor.h>

#include <vsg/app/Camera.h>
#include <vsg/core/ref_ptr.h>
#include <vsgraysim/render/VulkanSceneRenderer.h>
#include <memory>

namespace vsg {class Device; class Group; class ImageView; class Node; class View;}
namespace vsgraysim::render {

// Display-only graph. Scene data and sensor render targets never enter it.
class SceneHdr {
public:
    SceneHdr(vsg::Device&, VkExtent2D,vsg::View&);
    ~SceneHdr();
    static bool supports(vsg::Device&);
    bool supportsScreenReflection() const;
    vsg::ref_ptr<vsg::Node> passCommands(FramePassId) const;
    void bindOpaqueStages(const FramePlan&);
    vsg::ref_ptr<vsg::Group> preRenderCommands(vsg::Group&) const;
    VkExtent2D extent() const;
    vsg::ref_ptr<vsg::ImageView> sceneRadiance() const;
    SceneFrameImages images() const;
    void setInstances(std::vector<MotionInstance>,bool authoritative);
    void stageObjects(SceneFrameExecutor&,const std::function<void(vsg::ref_ptr<vsg::Object>)>& retire = {});
    /// Previous draws must be complete before replacing their targets.
    bool resize(VkExtent2D);
    vsg::ref_ptr<vsg::ProjectionMatrix> prepare(const vsg::Camera&,const FramePlan&);
    void submitted();
    void invalidate();
    void forgetPreviousObjects();
    vsg::ref_ptr<vsg::Group> detachGeometry(std::span<const vsg::ref_ptr<vsg::VertexIndexDraw>>);
    bool usesHistory() const;
    bool usesReflectionHistory() const;
    void readTimings(FrameStats&) const;
private:
    struct Impl;
    std::unique_ptr<Impl> state_;
};
}
