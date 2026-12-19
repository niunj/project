#pragma once

#include "VulkanComputeDispatch.h"
#include <vsg/commands/Dispatch.h>
#include <vsg/state/Descriptor.h>
#include <vsg/vk/Device.h>
#include <memory>
#include <string_view>

namespace rockyenv {

// Bridges existing image and buffer uploads to one native compute layout.
// Multiple kernels and resource variants reuse that layout and descriptor pool.
class NativeComputeGrid : public vsg::Inherit<vsg::Object,NativeComputeGrid> {
public:
    std::vector<std::string_view> shaders;
    std::vector<vsg::Descriptors> resources;
    uint32_t pushBytes=0;

    void traverse(vsg::Visitor&) override;
    void traverse(vsg::ConstVisitor&) const override;
    void compile(vsg::Context&);
    void record(VkCommandBuffer,uint32_t kernel,uint32_t slot,VkExtent3D,std::span<const std::byte>) const;

private:
    vsg::ref_ptr<vsg::Device> device_;
    std::unique_ptr<vsgraysim::render::VulkanComputeDispatch> compute_;
};

class NativeGridStep : public vsg::Inherit<vsg::Dispatch,NativeGridStep> {
public:
    NativeGridStep(vsg::ref_ptr<NativeComputeGrid> grid,uint32_t kernel,uint32_t slot,VkExtent3D groups,
                   vsg::ref_ptr<vsg::Data> push={});
    void traverse(vsg::Visitor&) override;
    void traverse(vsg::ConstVisitor&) const override;
    void compile(vsg::Context&) override;
    void record(vsg::CommandBuffer&) const override;

private:
    vsg::ref_ptr<NativeComputeGrid> grid_;
    vsg::ref_ptr<vsg::Data> push_;
    uint32_t kernel_,slot_;
};

}
