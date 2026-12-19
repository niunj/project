#include <rocky_env/SensorRecorderBridge.h>
/// @file ViewportContext.cpp
#include "ViewportContext.h"

#include "IViewportFeature.h"
#include "VsgQtWidget.h"

#include <vsg/app/Camera.h>
#include <vsg/state/ViewDependentState.h>
#include <vsg/vk/Context.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <vector>

namespace vsgraysim { namespace viewport3d {

void ViewportContext::removeFromWorld(vsg::ref_ptr<vsg::Node> node)
{
    if (!node) return;
    auto erase_from = [&node](vsg::Group* g) {
        if (!g) return;
        auto& ch = g->children;
        ch.erase(std::remove(ch.begin(), ch.end(), node), ch.end());
    };
    erase_from(world_root_.get());
    erase_from(content_root_.get());   // 内容根(锚点 ENU)下的特效同样要摘除
}

void ViewportContext::addToOverlay(vsg::ref_ptr<vsg::Node> node)
{
    if (widget_ && node) widget_->addToOverlay(node);
}

vsg::ref_ptr<vsg::Options> ViewportContext::options() const
{
    return widget_ ? widget_->options() : nullptr;
}

vsgraysim::render::SceneFrameExecutor* ViewportContext::viewer() const
{
    return widget_ ? widget_->viewer() : nullptr;
}

vsg::Camera* ViewportContext::camera() const
{
    return widget_ ? widget_->camera() : nullptr;
}
void ViewportContext::setShadowRange(double distanceMetres, double depthBias)
{
    auto* view = widget_ ? widget_->view() : nullptr;
    if (!view || !view->viewDependentState) return;
    view->viewDependentState->maxShadowDistance = distanceMetres;
    view->viewDependentState->shadowMapBias = depthBias;
}

rockyenv::sensor::SensorDevicePtr ViewportContext::sensorDevice() const {
    auto* host=window();
    if(!host)return {};
    return rockyenv::sensor::SensorRecorderBridge::share(host->getDevice());
}
vsg::Window* ViewportContext::window() const { return widget_ ? widget_->window() : nullptr; }
vsg::Group* ViewportContext::preRenderRoot() const { return widget_ ? widget_->preRenderRoot() : nullptr; }
vsg::Group* ViewportContext::environmentCompute() const { return widget_ ? widget_->environmentCompute() : nullptr; }

vsgraysim::render::SceneCompiler::ContextSelectionFunction ViewportContext::sceneCompileContexts() const
{
    std::vector<vsg::ref_ptr<const vsg::View>> views;
    if (auto* view = widget_ ? widget_->view() : nullptr) {
        views.emplace_back(view);
        if (view->viewDependentState) {
            for (const auto& shadow : view->viewDependentState->shadowMaps)
                views.emplace_back(shadow.view);
        }
    }
    return [views = std::move(views)](vsg::Context& context) {
        const auto view = context.view.ref_ptr();
        return view && std::find(views.begin(), views.end(), view) != views.end();
    };
}

void ViewportContext::requestCompile()
{
    if (!widget_) return;
    widget_->requestCompile();
}

void ViewportContext::resetCamera()
{
    if (widget_) widget_->resetCamera();
}

IViewportFeature* ViewportContext::findFeature(const std::string& id) const
{
    return feature_lookup_ ? feature_lookup_(id) : nullptr;
}

}} // namespace vsgraysim::viewport3d
