#pragma once
#include <vsg/commands/Command.h>
#include <vsg/app/Window.h>
#include <functional>
#include <memory>
#include <vector>
#include <string>

namespace vsgraysim::render {
class VulkanUiPass;
// Adapter for tools still recording the legacy render graph. This is the
// only translation from its command buffer to the product Vulkan UI pass.
class PreviewUiCommand final : public vsg::Inherit<vsg::Command, PreviewUiCommand> {
public:
    PreviewUiCommand(vsg::ref_ptr<vsg::Window>,int family,uint32_t minimumImages,const std::string& font);
    ~PreviewUiCommand() override;
    void record(vsg::CommandBuffer&) const override;
    void add(std::function<bool()>);
private:
    vsg::ref_ptr<vsg::Window> window_;
    std::unique_ptr<VulkanUiPass> ui_;
    std::vector<std::function<bool()>> draws_;
};
}
