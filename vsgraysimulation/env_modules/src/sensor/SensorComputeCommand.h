#pragma once
#include <rocky_env/SensorDispatch.h>
#include <vsg/commands/Command.h>
#include <vsg/state/Descriptor.h>
#include <vsg/state/StateCommand.h>
#include <vsg/state/ShaderStage.h>

namespace rockyenv::sensor {
// Legacy scene uploads can still supply image/buffer handles. No scene-graph
// pipeline, descriptor set, push-constant state or dispatch node is needed.
class SensorComputeCommand final : public vsg::Inherit<vsg::Command,SensorComputeCommand> {
public:
    SensorComputeCommand(const vsg::ref_ptr<vsg::ShaderStage>&,vsg::Descriptors,VkExtent3D,
                         vsg::ref_ptr<vsg::Data> push={},vsg::Descriptors cloud={});
    SensorComputeCommand(const vsg::ShaderStages&,vsg::Descriptors,VkExtent3D,
                         vsg::ref_ptr<vsg::Data>,std::shared_ptr<vsgraysim::render::VulkanRayScene>);
    void compile(vsg::Context&) override;
    void record(vsg::CommandBuffer&) const override;
    void traverse(vsg::ConstVisitor&) const override;
private:
    vsg::Descriptors bindings_,cloud_;
    VkExtent3D groups_;
    vsg::ref_ptr<vsg::Data> push_;
    std::vector<uint32_t> code_;
    std::array<std::vector<uint32_t>,3> rayCode_;
    std::shared_ptr<vsgraysim::render::VulkanRayScene> scene_;
    uint32_t deviceID_{};
    std::unique_ptr<SensorDispatch> pass_;
};

class SensorGraphicsCommand final : public vsg::Inherit<vsg::StateCommand,SensorGraphicsCommand> {
public:
    SensorGraphicsCommand(const vsg::ShaderStages&,VkExtent2D,bool scene,bool additive,
                          vsg::Descriptors,vsg::Descriptors,vsg::Descriptors);
    void compile(vsg::Context&) override;
    void record(vsg::CommandBuffer&) const override;
    void traverse(vsg::ConstVisitor&) const override;
private:
    std::array<vsg::Descriptors,3> resources_;
    std::array<std::vector<uint32_t>,2> code_;
    VkExtent2D extent_;
    bool scene_,additive_;
    uint32_t deviceID_{};
    std::unique_ptr<SensorDispatch> pass_;
};
}
