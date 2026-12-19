#include <vsgraysim/render/VulkanSceneRenderer.h>
#include <vsgraysim/render/VulkanPlatform.h>
#include <vsgraysim/render/SceneGpuPages.h>
#include <vsgraysim/render/VoxelSceneResources.h>

#include <vsgraysim/render/FrameImagePlan.h>
#include "SceneHdr.h"
#include "VoxelOpaquePass.h"
#include "VsgFrameRecording.h"
#include "VsgRenderScope.h"
#include "ShadowAttachments.h"
#include <rocky_env/SensorRecorderBridge.h>

#include <vsg/all.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <stdexcept>
#include <utility>

namespace vsgraysim::render {
namespace {
using Clock = std::chrono::steady_clock;

double elapsedMs(Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

void check(VkResult result, const char* operation)
{
    if (result != VK_SUCCESS) throw vsg::Exception{operation, result};
}

class VoxelTransparentPass : public vsg::Inherit<vsg::Node,VoxelTransparentPass> {
public:
    explicit VoxelTransparentPass(vsg::ref_ptr<VoxelOpaquePass> draw):draw_(std::move(draw)) {}
    using vsg::Node::accept;
    void accept(vsg::RecordTraversal& traversal) const override { draw_->recordTransparent(traversal); }
private:
    vsg::ref_ptr<VoxelOpaquePass> draw_;
};

class VoxelShadowPass : public vsg::Inherit<vsg::Node,VoxelShadowPass> {
public:
    VoxelShadowPass(vsg::ref_ptr<VoxelOpaquePass> draw,const VoxelOpaqueScene& scene,const bool& ready)
        :draw_(std::move(draw)),scene_(scene),ready_(ready) {}
    using vsg::Node::accept;
    void accept(vsg::RecordTraversal& traversal) const override { if(ready_)draw_->recordShadow(traversal,scene_); }
private:
    vsg::ref_ptr<VoxelOpaquePass> draw_;
    const VoxelOpaqueScene& scene_;
    const bool& ready_;
};

class SceneViewLighting : public vsg::Inherit<vsg::ViewDependentState, SceneViewLighting> {
public:
    explicit SceneViewLighting(vsg::View* view):Inherit(view) {}
    void compile(vsg::Context& context) override {
        if(compiled)return;
        bool managed=false;
        view->getValue("externalShadowLayouts",managed);
        if(managed&&preRenderSwitch&&(view->features&vsg::RECORD_SHADOW_MAPS))
            attachments=ShadowAttachments::create(*shadowDepthImage,*context.device);
        Inherit::compile(context);
        if(attachments) {
            preRenderCommandGraph->queueFamily=graphicsFamily;
            attachments->bind(*this,context);
        }
    }

    int graphicsFamily=-1;
    vsg::ref_ptr<ShadowAttachments> attachments;
};

class InitializeShadowDepth : public vsg::Inherit<vsg::Command,InitializeShadowDepth> {
public:
    explicit InitializeShadowDepth(const vsg::ref_ptr<ShadowAttachments>& attachments):attachments_(attachments) {}
    void record(vsg::CommandBuffer& command) const override {
        if(attachments_)attachments_->initialize(command);
    }
private:
    const vsg::ref_ptr<ShadowAttachments>& attachments_;
};

// The VSG recording adapter carries device and size without a surface.
class OffscreenContext : public vsg::Inherit<vsg::Window, OffscreenContext> {
public:
    OffscreenContext(vsg::ref_ptr<vsg::Device> device, VkExtent2D extent)
        : Inherit(vsg::WindowTraits::create())
    {
        setDevice(std::move(device));
        _extent2D = extent;
    }

    bool valid() const override { return true; }
    bool visible() const override { return false; }
    const char* instanceExtensionSurfaceName() const override { return nullptr; }

protected:
    void _initSurface() override { throw std::logic_error("offscreen rendering has no surface"); }
};

vsg::ref_ptr<vsg::Device> bridgeDevice(const std::shared_ptr<VulkanInstance>& instance,
    VulkanAdapter adapter,bool presentation) {
    return rockyenv::sensor::SensorRecorderBridge::attach(
        std::make_shared<VulkanSceneDevice>(instance,adapter,presentation));
}

class SwapchainImage : public vsg::Inherit<vsg::Image,SwapchainImage> {
public:
    SwapchainImage(VkImage image,vsg::Device* device,std::shared_ptr<VulkanSwapchain> generation)
        :Inherit(image,device),generation_(std::move(generation)) {
        imageType=VK_IMAGE_TYPE_2D;
        format=generation_->format().format;
        const auto size=generation_->extent();
        extent={size.width,size.height,1};
        mipLevels=arrayLayers=1;
        samples=VK_SAMPLE_COUNT_1_BIT;
        tiling=VK_IMAGE_TILING_OPTIMAL;
        usage=generation_->usage();
    }
private:
    ~SwapchainImage() override {
        for(auto& data:_vulkanData)data.image=VK_NULL_HANDLE;
    }
    std::shared_ptr<VulkanSwapchain> generation_;
};

// Legacy features can query the device, attachments and viewport size. The
// compatibility Window never acquires or presents an image.
class NativeSceneWindow : public vsg::Inherit<vsg::Window,NativeSceneWindow> {
public:
    NativeSceneWindow(vsg::ref_ptr<vsg::Device> device,VulkanAdapter adapter,
                      std::shared_ptr<VulkanSurface> surface,VkExtent2D size)
        :Inherit(vsg::WindowTraits::create()),adapter(adapter),surface_(std::move(surface)) {
        setDevice(device);
        presentQueue=device->getQueue(adapter.present);
        if(!presentQueue||!device->getQueue(adapter.graphics))throw std::runtime_error("Vulkan presentation queues unavailable");
        _depthFormat=VK_FORMAT_D32_SFLOAT;
        const auto limits=device->getPhysicalDevice()->getProperties().limits;
        const auto counts=limits.framebufferColorSampleCounts&limits.framebufferDepthSampleCounts;
        _framebufferSamples=counts&VK_SAMPLE_COUNT_4_BIT?VK_SAMPLE_COUNT_4_BIT:VK_SAMPLE_COUNT_1_BIT;
        _traits->samples=_framebufferSamples;
        recreate(size);
    }

    bool valid() const override {return bool(swapchain);}
    bool visible() const override {return false;}
    const char* instanceExtensionSurfaceName() const override {return nullptr;}

    void recreate(VkExtent2D size) {
        const auto old=swapchain?swapchain->vk():VK_NULL_HANDLE;
        auto next=std::make_shared<VulkanSwapchain>(*_device,adapter,surface_,size,
            old?swapchain->format():VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_SRGB,VK_COLOR_SPACE_SRGB_NONLINEAR_KHR},old);
        if(old&&next->format().format!=swapchain->format().format)
            throw std::runtime_error("presentation format changed during resize");
        Frames frames;
        for(const auto handle:next->images()) {
            auto image=SwapchainImage::create(handle,_device.get(),next);
            auto view=vsg::ImageView::create(image,VK_IMAGE_ASPECT_COLOR_BIT);
            view->compile(_device);
            frames.push_back({std::move(view),{},{},{}});
        }
        _frames=std::move(frames);
        _indices.assign(_frames.size(),_frames.size());
        slotSerials.assign(_frames.size(),0);
        _imageFormat=next->format();
        _extent2D=next->extent();
        swapchain=std::move(next);
    }

    uint32_t acquireSlot(uint64_t completed) const {
        const auto free=std::find_if(slotSerials.begin(),slotSerials.end(),[completed](auto serial){return serial<=completed;});
        return uint32_t(free-slotSerials.begin());
    }
    void select(uint32_t image) {
        std::move_backward(_indices.begin(),_indices.end()-1,_indices.end());
        _indices.front()=image;
    }

    VulkanAdapter adapter;
    vsg::ref_ptr<vsg::Queue> presentQueue;
    std::shared_ptr<VulkanSwapchain> swapchain;
    std::vector<uint64_t> slotSerials;
private:
    void _initSurface() override {throw std::logic_error("native surface is owned by the Vulkan renderer");}
    std::shared_ptr<VulkanSurface> surface_;
};

struct OutputSlot {
    VkImage image;
    OutputImagePlans plans;
    OutputImageState state=OutputImageState::New;

    OutputSlot(VkImage target,VkPipelineStageFlags acquire)
        :image(target),plans(compileOutputImagePlans(target,acquire)) {}
};

class OutputAttachments : public vsg::Inherit<vsg::Object,OutputAttachments> {
public:
    VkExtent2D extent{};
    vsg::ImageViews views;
    OutputAttachmentPlans plans;
    uint64_t lastUse=0;
};

struct OutputFrame {
    OutputSlot* slot=nullptr;
    VkExtent2D extent{};
    VkFormat format=VK_FORMAT_UNDEFINED;
    VkBuffer copyTarget=VK_NULL_HANDLE;
    OutputAttachments* attachments=nullptr;
};

enum class OutputStage { Draw, Copy, Present };

class OutputCommands : public vsg::Inherit<vsg::Command,OutputCommands> {
public:
    OutputCommands(const OutputFrame& frame,OutputStage stage) :frame_(frame),stage_(stage) {}

    void record(vsg::CommandBuffer& command) const override {
        const auto& slot=*frame_.slot;
        switch(stage_) {
            case OutputStage::Draw:
                slot.plans.beforeDraw[size_t(slot.state)].record(command);
                (frame_.attachments->lastUse?frame_.attachments->plans.reuse:frame_.attachments->plans.first).record(command);
                break;
            case OutputStage::Copy:
                if(frame_.copyTarget)slot.plans.copyToHost(command,slot.image,frame_.copyTarget,frame_.extent);
                break;
            case OutputStage::Present:
                slot.plans.beforePresent[bool(frame_.copyTarget)].record(command);
                break;
        }
    }
private:
    const OutputFrame& frame_;
    OutputStage stage_;
};

constexpr VkFormat offscreenColor = VK_FORMAT_B8G8R8A8_SRGB;
constexpr VkFormat offscreenDepth = VK_FORMAT_D32_SFLOAT;
constexpr vsg::vec4 clearColor{.10f, .11f, .13f, 1.f};

bool supportsRgbaReadback(VkFormat format) {
    return format==VK_FORMAT_B8G8R8A8_UNORM || format==VK_FORMAT_B8G8R8A8_SRGB ||
        format==VK_FORMAT_R8G8B8A8_UNORM || format==VK_FORMAT_R8G8B8A8_SRGB;
}

vsg::ref_ptr<vsg::ImageView> makeTarget(vsg::Device& device, VkExtent2D extent, VkFormat format,
                                        VkSampleCountFlagBits samples, VkImageUsageFlags usage,
                                        VkImageAspectFlags aspect)
{
    auto image = vsg::Image::create();
    image->imageType = VK_IMAGE_TYPE_2D;
    image->format = format;
    image->extent = {extent.width, extent.height, 1};
    image->mipLevels = image->arrayLayers = 1;
    image->samples = samples;
    image->tiling = VK_IMAGE_TILING_OPTIMAL;
    image->usage = usage;
    return vsg::createImageView(&device, image, aspect);
}

VkSampleCountFlagBits configureOutput(vsg::Device& device,VkExtent2D extent,VkFormat format,vsg::RenderGraph& graph)
{
    if (!extent.width || !extent.height) throw std::invalid_argument("empty output frame size");
    const auto limits = device.getPhysicalDevice()->getProperties().limits;
    const bool multisampled = (limits.framebufferColorSampleCounts & limits.framebufferDepthSampleCounts &
                               VK_SAMPLE_COUNT_4_BIT) != 0;
    const auto samples = multisampled ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT;
    vsg::AttachmentDescription color{};
    color.format = format;
    color.samples = VK_SAMPLE_COUNT_1_BIT;
    color.loadOp = multisampled ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_CLEAR;
    color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    color.initialLayout = color.finalLayout = outputAttachmentLayout;
    auto depthAttachment = color;
    depthAttachment.format = offscreenDepth;
    depthAttachment.samples = samples;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.initialLayout = depthAttachment.finalLayout = outputDepthLayout;
    vsg::RenderPass::Attachments attachments{color, depthAttachment};
    vsg::SubpassDescription subpass;
    subpass.depthStencilAttachments = {{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL}};
    if (multisampled) {
        auto colorMsaa = color;
        colorMsaa.samples = samples;
        colorMsaa.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        colorMsaa.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments.push_back(colorMsaa);
        subpass.colorAttachments = {{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
        subpass.resolveAttachments = {{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    } else {
        subpass.colorAttachments = {{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    }
    graph.renderPass=vsg::RenderPass::create(&device,attachments,vsg::RenderPass::Subpasses{subpass},
        vsg::RenderPass::Dependencies{});
    graph.windowResizeHandler = nullptr;
    graph.renderArea = {{0, 0}, extent};
    graph.viewportState->set(0, 0, extent.width, extent.height);
    graph.setClearValues(clearColor, {0.f, 0});
    return samples;
}
}

void waitForSceneDraws(SceneFrameExecutor& viewer)
{
    for (const auto& task : viewer.recordAndSubmitTasks) {
        for (size_t index = 0; auto fence = task->fence(index); ++index) {
            if (!fence->hasDependencies()) continue;
            const auto result = fence->wait(UINT64_MAX);
            if (result != VK_SUCCESS)
                throw std::runtime_error("scene draw fence failed (VkResult=" + std::to_string(result) + ")");
        }
    }
}

struct VulkanSceneRenderer::Impl {
    enum class AttachmentKind { Scene, Output, Shadow, LocalLighting };
    struct Flight {
        uint64_t serial;
        std::vector<vsg::ref_ptr<vsg::Fence>> fences;
        std::vector<std::shared_ptr<const scene_graph::DrawResources>> drawResources;
    };
    struct Retirement {
        uint64_t serial;
        vsg::ref_ptr<vsg::Object> resource;
        AttachmentKind kind=AttachmentKind::Scene;
        uint64_t contentRevision=0;
    };
    std::deque<Flight> flights;
    std::deque<Retirement> retirements;
    uint64_t submittedSerial=0;
    vsg::ref_ptr<vsg::Window> context;
    vsg::ref_ptr<NativeSceneWindow> window;
    vsg::ref_ptr<vsg::Device> device;
    std::unique_ptr<SceneFrameExecutor> viewer = std::make_unique<SceneFrameExecutor>();
    vsg::ref_ptr<vsg::Camera> camera;
    vsg::ref_ptr<vsg::View> view;
    vsg::ref_ptr<vsg::Group> root = vsg::Group::create();
    vsg::ref_ptr<vsg::Group> overlay = vsg::Group::create();
    vsg::ref_ptr<vsg::Group> preRender = vsg::Group::create();
    vsg::ref_ptr<vsg::Group> environmentCompute = vsg::Group::create();
    vsg::ref_ptr<vsg::Group> localLighting = vsg::Group::create();
    vsg::ref_ptr<vsg::Group> outputOverlay = vsg::Group::create();
    vsg::ref_ptr<vsg::RenderGraph> output;
    std::unique_ptr<SceneHdr> hdr;
    std::unique_ptr<VoxelSceneResources> voxelResources;
    vsg::ref_ptr<VoxelOpaquePass> voxelOpaquePass;
    VoxelOpaqueScene voxelOpaqueScene;
    bool voxelShadowReady=false;
    std::vector<OutputSlot> outputSlots;
    size_t outputColorIndex=0;
    VkExtent2D requestedExtent{};
    uint32_t graphicsFamily=VK_QUEUE_FAMILY_IGNORED;
    vsg::ref_ptr<OutputAttachments> outputAttachments;
    vsg::ref_ptr<ShadowAttachments> shadowAttachments;
    OutputFrame outputFrame;
    vsg::ref_ptr<vsg::Buffer> readback;
    FrameStats stats;
    FramePlan submittedPlan;
    unsigned historyWriteSlot = 0;
    bool canCopyOutput = false;
    bool resizePending = false;
    bool compiled = false;
    bool compileRequested = false;
    bool halted = false;
    bool compute = false;

    void initialize(VkExtent2D extent, bool useHdr);
    VkExtent2D extent() const;
    void prepareGraph();
    void bindFramePlan(const FramePlan&,vsg::CommandGraph& preparation,vsg::CommandGraph& main);
    bool supportsReadback() const;
    void prepareOutputAttachments(VkExtent2D);
    void bindWindowImages();
    vsg::ref_ptr<vsg::Framebuffer> makeOutputFramebuffer(vsg::ref_ptr<vsg::ImageView>) const;
    void prepareOutput(const FramePlan&);
    VkBuffer prepareReadback(VkExtent2D);
    void readPixels(FramePixels&);
    void collectRetirements();
    void releaseFence(const vsg::Fence&);
    ~Impl();
};

VulkanSceneRenderer::Impl::~Impl() {
    if(!viewer)return;
    viewer->close();
    if(!window&&!shadowAttachments&&retirements.empty()&&flights.empty())return;
    try {
        waitForSceneDraws(*viewer);
        if(window)check(window->presentQueue->waitIdle(),"wait for window presentation");
        collectRetirements();
    } catch(...) {
        try { viewer->deviceWaitIdle(); } catch(...) {}
    }
    auto* lighting=dynamic_cast<SceneViewLighting*>(view->viewDependentState.get());
    if(shadowAttachments&&lighting&&lighting->attachments==shadowAttachments) {
        shadowAttachments->unbind(*lighting);
        lighting->attachments.reset();
    }
    shadowAttachments.reset();
}

void VulkanSceneRenderer::Impl::releaseFence(const vsg::Fence& fence)
{
    // VSG resets this fence for reuse in RecordAndSubmitTask::start().
    // The previous submission must already be complete before that reset.
    for(auto& flight:flights)
        std::erase_if(flight.fences,[&](const auto& entry){return entry.get()==&fence;});
}

void VulkanSceneRenderer::Impl::collectRetirements()
{
    while(!flights.empty()) {
        auto& oldest=flights.front();
        std::erase_if(oldest.fences,[](const auto& fence) {
            const auto status=fence->status();
            if(status==VK_NOT_READY)return false;
            check(status,"query scene frame fence");
            return true;
        });
        if(!oldest.fences.empty())break;
        stats.completedSerial=oldest.serial;
        flights.pop_front();
    }
    while(!retirements.empty()&&retirements.front().serial<=stats.completedSerial) {
        const auto& retired=retirements.front();
        if(retired.kind==AttachmentKind::Output)++stats.outputAttachmentSetsReleased;
        if(retired.kind==AttachmentKind::Scene)++stats.releasedResources;
        if(retired.kind==AttachmentKind::LocalLighting) {
            ++stats.lightingGenerationsReleased;
            stats.lastLightingReleasedRevision=retired.contentRevision;
            stats.lastLightingReleasedSerial=retired.serial;
        }
        retirements.pop_front();
    }
    if(voxelResources)voxelResources->collectGeometryPages();
}

void VulkanSceneRenderer::Impl::initialize(VkExtent2D size, bool useHdr)
{
    auto perspective = vsg::Perspective::create(60., double(size.width) / size.height, 1., 50000.);
    auto look = vsg::LookAt::create(vsg::dvec3(0., 50., 100.), vsg::dvec3{}, vsg::dvec3(0., 1., 0.));
    camera = vsg::Camera::create(perspective, look, vsg::ViewportState::create(size));
    view = vsg::View::create(camera);
    auto sceneLighting=SceneViewLighting::create(view.get());
    view->viewDependentState=sceneLighting;
    view->setValue("externalShadowLayouts",true);
    view->viewDependentState->maxShadowDistance = 12000.;
    view->viewDependentState->shadowMapBias = .00005;
    if (!std::getenv("VSGRAYSIM_REFERENCE_DIRECT_SHADOWS")) {
        view->setValue("directionalShadowsNearDistance", 72.0);
        view->viewDependentState->shadowMapBias = .000002;
    }
    view->addChild(root);
    view->addChild(overlay);

    graphicsFamily=window?window->adapter.graphics:device->getQueues().front()->queueFamilyIndex();
    auto graph=vsg::CommandGraph::create(device,int(graphicsFamily));
    output=VsgRenderScope::create();
    configureOutput(*device,size,window?window->swapchain->format().format:offscreenColor,*output);
    if (window) {
        window->setRenderPass(output->renderPass);
        bindWindowImages();
    } else {
        auto color=makeTarget(*device,size,offscreenColor,VK_SAMPLE_COUNT_1_BIT,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        prepareOutputAttachments(size);
        outputSlots.emplace_back(color->image->vk(device->deviceID),0);
        output->framebuffer=makeOutputFramebuffer(color);
        canCopyOutput=true;
    }
    if (useHdr && SceneHdr::supports(*device)) {
        try {
            hdr = std::make_unique<SceneHdr>(*device, size, *view);
        } catch (const vsg::Exception& error) {
            vsg::warn("HDR viewport fallback: ", error.message);
        } catch (const std::exception& error) {
            vsg::warn("HDR viewport fallback: ", error.what());
        }
    }
    if(hdr&&voxelOpaqueDrawsEnabled()) {
        voxelOpaquePass=VoxelOpaquePass::create();
        // The world still supplies legacy draws and light state. The explicit
        // voxel batch runs before the opaque export and transparent bins.
        view->children.insert(view->children.begin()+1,voxelOpaquePass);
    }
    // VSG submits shadow maps at -1. Scene resources such as the cloud field
    // can be sampled there, so populate them earlier on the same queue.
    sceneLighting->graphicsFamily=graph->queueFamily;
    auto preparation = vsg::CommandGraph::create(device, graph->queueFamily);
    preparation->presentFamily = graph->presentFamily;
    preparation->submitOrder = -2;
    bindFramePlan(makeFramePlan({},0,0,bool(hdr),canCopyOutput,bool(window)),*preparation,*graph);
    viewer->bind({preparation, graph});
    const auto& queueFamilies = device->getPhysicalDevice()->getQueueFamilyProperties();
    compute = graph->queueFamily >= 0 &&
        (queueFamilies.at(size_t(graph->queueFamily)).queueFlags & VK_QUEUE_COMPUTE_BIT);
}

void VulkanSceneRenderer::Impl::bindFramePlan(const FramePlan& plan,vsg::CommandGraph& preparation,vsg::CommandGraph& main)
{
    using Id=FramePassId;
    if(hdr)hdr->bindOpaqueStages(plan);
    for(const auto& entry:plan.passes) {
        const auto id=entry.pass.id;
        switch(id) {
            case Id::PrepareScene:
                preparation.addChild(hdr?hdr->preRenderCommands(*preRender):preRender);
                break;
            case Id::EnvironmentCompute:
                preparation.addChild(hdr?hdr->preRenderCommands(*environmentCompute):environmentCompute);
                break;
            case Id::LocalLighting:
                preparation.addChild(hdr?hdr->preRenderCommands(*localLighting):localLighting);
                break;
            case Id::Opaque:
            case Id::Motion:
            case Id::TemporalResolve:
                main.addChild(hdr->passCommands(id));
                break;
            case Id::ExportOpaque:
            case Id::DepthPyramid:
            case Id::ScreenReflection:
                // These stages share the opaque view's VSG bin boundary.
                break;
            case Id::Transparent:
                if(voxelOpaquePass) {
                    auto transparent=vsg::Layer::create(10,0.,VoxelTransparentPass::create(voxelOpaquePass));
                    transparent->mask=~vsg::Mask(1);
                    view->addChild(transparent);
                }
                break;
            case Id::ShadowDepth:
                preparation.addChild(InitializeShadowDepth::create(shadowAttachments));
                if(voxelOpaquePass)
                    view->children.insert(view->children.begin(),
                        VoxelShadowPass::create(voxelOpaquePass,voxelOpaqueScene,voxelShadowReady));
                break;
            case Id::PrepareOutput:
                main.addChild(OutputCommands::create(outputFrame,OutputStage::Draw));
                break;
            case Id::ToneMap:
                output->addChild(hdr->passCommands(id));
                break;
            case Id::DirectScene:
                output->addChild(view);
                break;
            case Id::OutputOverlay:
                output->setValue("render_pass",std::string(framePassName(plan.contains(Id::ToneMap)?Id::ToneMap:Id::DirectScene)));
                output->addChild(outputOverlay);
                main.addChild(output);
                break;
            case Id::Readback: {
                auto command=OutputCommands::create(outputFrame,OutputStage::Copy);
                command->setValue("render_pass",std::string(framePassName(id)));
                main.addChild(command);
                break;
            }
            case Id::Present: {
                auto command=OutputCommands::create(outputFrame,OutputStage::Present);
                command->setValue("render_pass",std::string(framePassName(id)));
                main.addChild(command);
                break;
            }
            default:
                throw std::logic_error("frame pass has no VSG binding");
        }
    }
}

VkExtent2D VulkanSceneRenderer::Impl::extent() const
{
    return context->extent2D();
}

void VulkanSceneRenderer::Impl::prepareGraph()
{
    const auto size = extent();
    const auto previous = hdr ? hdr->extent() : size;
    const bool resizeHdr = hdr && size.width && size.height &&
        (size.width != previous.width || size.height != previous.height);
    if (!compileRequested && !resizeHdr && (compiled || root->children.empty())) return;
    compileRequested = true;
    const auto start = Clock::now();
    if (compiled) waitForSceneDraws(*viewer);
    stats.graphFenceWaitMs = elapsedMs(start);
    if (resizeHdr && hdr->resize(size)) historyWriteSlot=0;
    const auto result = viewer->compile();
    if (!result) throw vsg::Exception{"viewport compilation failed: " + result.message, result.result};
    const auto* lighting=dynamic_cast<const SceneViewLighting*>(view->viewDependentState.get());
    const auto binding=lighting?lighting->attachments:nullptr;
    if(binding!=shadowAttachments) {
        if(shadowAttachments)
            retirements.push_back({shadowAttachments->lastUse,std::move(shadowAttachments),AttachmentKind::Shadow});
        shadowAttachments=binding;
    }
    compiled = true;
    compileRequested = false;
    stats.graphPreparationMs = elapsedMs(start);
    stats.graphPreparationTotalMs += stats.graphPreparationMs;
    ++stats.graphCompilations;
}

void VulkanSceneRenderer::Impl::prepareOutputAttachments(VkExtent2D size)
{
    if(outputAttachments&&outputAttachments->extent.width==size.width&&outputAttachments->extent.height==size.height)
        return;

    auto next=OutputAttachments::create();
    next->extent=size;
    const auto& descriptions=output->renderPass->attachments;
    next->views.resize(descriptions.size());
    std::vector<OutputAttachmentBinding> bindings;
    uint64_t bytes=0;
    for(size_t i=0;i<descriptions.size();++i) {
        if(i==outputColorIndex)continue;
        const auto& description=descriptions[i];
        const auto aspect=vsg::computeAspectFlagsForFormat(description.format);
        const auto depthUsage=window?window->traits()->depthImageUsage:VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        const VkImageUsageFlags usage=(aspect&VK_IMAGE_ASPECT_DEPTH_BIT)?depthUsage:VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        auto target=makeTarget(*device,size,description.format,description.samples,usage,aspect);
        bytes+=target->image->getMemoryRequirements(device->deviceID).size;
        bindings.push_back({target->image->vk(device->deviceID),aspect});
        next->views[i]=std::move(target);
    }
    next->plans=compileOutputAttachmentPlans(bindings);
    if(outputAttachments) {
        stats.outputAttachmentLastRetiredSerial=outputAttachments->lastUse;
        retirements.push_back({outputAttachments->lastUse,std::move(outputAttachments),AttachmentKind::Output});
        ++stats.outputAttachmentSetsRetired;
    }
    outputAttachments=std::move(next);
    ++stats.outputAttachmentSetsAllocated;
    stats.outputAttachmentBytes=bytes;
    stats.outputAttachmentImages=uint32_t(bindings.size());
}

vsg::ref_ptr<vsg::Framebuffer> VulkanSceneRenderer::Impl::makeOutputFramebuffer(vsg::ref_ptr<vsg::ImageView> color) const
{
    auto views=outputAttachments->views;
    views[outputColorIndex]=std::move(color);
    const auto size=outputAttachments->extent;
    return vsg::Framebuffer::create(output->renderPass,views,size.width,size.height,1);
}

void VulkanSceneRenderer::Impl::bindWindowImages()
{
    const auto size=window->swapchain->extent();
    prepareOutputAttachments(size);
    outputSlots.clear();
    outputSlots.reserve(window->numFrames());
    for(size_t slot=0;slot<window->numFrames();++slot) {
        auto image=window->imageView(slot);
        outputSlots.emplace_back(image->image->vk(device->deviceID),VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
        window->frame(slot).framebuffer=makeOutputFramebuffer(std::move(image));
    }
    output->framebuffer=window->framebuffer(0);
    output->renderArea={{0,0},size};
    output->viewportState->set(0,0,size.width,size.height);
    canCopyOutput=window->swapchain->usage()&VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
}

void VulkanSceneRenderer::Impl::prepareOutput(const FramePlan& plan)
{
    if(window) {
        const auto image=window->imageIndex();
        output->framebuffer=window->framebuffer(image);
        outputFrame={&outputSlots.at(image),extent(),window->swapchain->format().format};
    } else {
        outputFrame={&outputSlots.front(),extent(),offscreenColor};
    }
    outputFrame.attachments=outputAttachments;
    if(plan.contains(FramePassId::Readback))outputFrame.copyTarget=prepareReadback(outputFrame.extent);
}

VkBuffer VulkanSceneRenderer::Impl::prepareReadback(VkExtent2D size)
{
    const auto bytes = VkDeviceSize(size.width) * size.height * 4;
    if (!readback || readback->size < bytes) {
        auto buffer = vsg::createBufferAndMemory(device, bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
            VK_SHARING_MODE_EXCLUSIVE, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (!buffer) throw std::runtime_error("allocate frame readback buffer");
        readback = std::move(buffer);
        ++stats.readbackAllocations;
    }
    return readback->vk(device->deviceID);
}

bool VulkanSceneRenderer::Impl::supportsReadback() const
{
    if(!canCopyOutput)return false;
    if(!window)return true;
    return supportsRgbaReadback(window->swapchain->format().format);
}

void VulkanSceneRenderer::Impl::readPixels(FramePixels& pixels)
{
    pixels.extent = outputFrame.extent;
    pixels.format = outputFrame.format;
    const auto start = Clock::now();
    const auto size = size_t(pixels.extent.width) * pixels.extent.height * 4;
    const auto id = device->deviceID;
    auto memory = readback->getDeviceMemory(id);
    void* bytes = nullptr;
    check(memory->map(readback->getMemoryOffset(id), size, 0, &bytes), "map frame readback");
    struct UnmapReadback {
        vsg::DeviceMemory& memory;
        ~UnmapReadback() { memory.unmap(); }
    } mapped{*memory};
    auto* begin = static_cast<const unsigned char*>(bytes);
    pixels.bytes.assign(begin, begin + size);
    stats.readbackCpuMs = elapsedMs(start);
}

VulkanSceneRenderer::VulkanSceneRenderer(std::shared_ptr<VulkanInstance> instance,std::shared_ptr<VulkanSurface> surface,
    vsg::ref_ptr<vsg::Device> sharedDevice,VkExtent2D size,bool useHdr)
    : state_(std::make_unique<Impl>())
{
    auto& s = *state_;
    const auto adapter=selectVulkanAdapter(instance->vk(),surface->vk(),
        sharedDevice?sharedDevice->getPhysicalDevice()->vk():VK_NULL_HANDLE);
    if(sharedDevice&&sharedDevice->getQueue(adapter.graphics)&&sharedDevice->getQueue(adapter.present))
        s.device=std::move(sharedDevice);
    else s.device=bridgeDevice(instance,adapter,true);
    s.window=NativeSceneWindow::create(s.device,adapter,std::move(surface),size);
    s.context=s.window;
    s.requestedExtent=size;
    s.initialize(s.extent(), useHdr);
}

VulkanSceneRenderer::VulkanSceneRenderer(vsg::ref_ptr<vsg::Device> device, VkExtent2D extent, bool useHdr)
    : state_(std::make_unique<Impl>())
{
    auto& s = *state_;
    s.context = OffscreenContext::create(device, extent);
    s.device = std::move(device);
    s.initialize(extent, useHdr);
}

VulkanSceneRenderer::~VulkanSceneRenderer() = default;

vsg::ref_ptr<vsg::Device> VulkanSceneRenderer::createOffscreenDevice()
{
    auto instance=std::make_shared<VulkanInstance>();
    return bridgeDevice(instance,selectVulkanAdapter(instance->vk()),false);
}

std::shared_ptr<VulkanInstance> VulkanSceneRenderer::windowInstance() {
    static constexpr std::array extensions{VK_KHR_SURFACE_EXTENSION_NAME,"VK_KHR_xcb_surface"};
    // Hold one loader instance for the process, including Qt's final window
    // teardown. Some X11 ICDs cannot unload safely while Qt is shutting down.
    static const auto* instance=new std::shared_ptr<VulkanInstance>(std::make_shared<VulkanInstance>(extensions));
    return *instance;
}

bool VulkanSceneRenderer::frame(const FrameInput& input, bool wait, FramePixels* capture,
                                const std::function<void()>& beforeRecord)
{
    auto& s = *state_;
    if (capture) *capture = {};
    if (s.halted) return false;
    if (s.resizePending && s.window) {
        const auto start = Clock::now();
        const auto previous=s.extent();
        waitForSceneDraws(*s.viewer);
        check(s.window->presentQueue->waitIdle(),"retire presented swapchain images");
        s.collectRetirements();
        s.window->recreate(s.requestedExtent);
        s.bindWindowImages();
        const auto size=s.extent();
        if(previous.width!=size.width||previous.height!=size.height) {
            s.camera->projectionMatrix->changeExtent(previous,size);
            s.camera->viewportState->set(0,0,size.width,size.height);
        }
        s.resizePending = false;
        s.stats.outputResizeMs = elapsedMs(start);
        ++s.stats.outputResizes;
    }
    s.prepareGraph();
    if (!s.compiled) return true;
    const bool pageLifecycle=useSceneGpuPages();
    s.collectRetirements();
    const auto start = Clock::now();
    if (!s.viewer->advanceToNextFrame()) return false;
    uint32_t acquireSlot=0,presentImage=0;
    PresentationSync sync;
    if(s.window) {
        acquireSlot=s.window->acquireSlot(s.stats.completedSerial);
        if(acquireSlot>=s.window->numFrames()) {
            waitForSceneDraws(*s.viewer);
            s.collectRetirements();
            acquireSlot=s.window->acquireSlot(s.stats.completedSerial);
        }
        const auto result=s.window->swapchain->acquire(acquireSlot,presentImage);
        if(result==VK_ERROR_OUT_OF_DATE_KHR){s.resizePending=true;return true;}
        if(result!=VK_SUBOPTIMAL_KHR)check(result,"acquire native swapchain image");
        s.window->select(presentImage);
        sync={s.window->swapchain->acquired(acquireSlot),s.window->swapchain->finished(presentImage)};
    }

    struct ResetFrame {
        Impl& state;
        vsg::ref_ptr<vsg::ProjectionMatrix> projection;
        ~ResetFrame() {
            state.camera->projectionMatrix = projection;
        }
    } reset{s, s.camera->projectionMatrix};
    try {
        s.prepareGraph();
        auto sceneInput=input;
        const auto snapshot=s.voxelResources?s.voxelResources->snapshot():nullptr;
        if(snapshot) {
            sceneInput.simulationTime=snapshot->timeSeconds();
            sceneInput.contentRevision=snapshot->contentRevision;
            sceneInput.snapshotRevision=snapshot->revision;
            sceneInput.simulationTick=snapshot->tick;
        }
        const bool wet=s.hdr&&s.hdr->supportsScreenReflection()&&snapshot&&snapshot->weather.enabled&&
            !input.materialDiagnostic&&snapshot->weather.surface(sceneInput.simulationTime).wetness>0.;
        const auto plan=makeFramePlan(sceneInput,s.submittedSerial+1,s.historyWriteSlot,bool(s.hdr),
            capture&&s.supportsReadback(),bool(s.window),wet);
        if(s.hdr) {
            if(s.voxelResources) {
                s.hdr->setInstances(s.voxelResources->motionInstances(snapshot),bool(snapshot));
            }
            std::function<void(vsg::ref_ptr<vsg::Object>)> retire;
            if(pageLifecycle)retire=[this](auto object){retireSceneResource(std::move(object));};
            s.hdr->stageObjects(*s.viewer,retire);
        }
        s.prepareOutput(plan);
        if (beforeRecord) beforeRecord();
        if(s.voxelResources) {
            s.voxelResources->prepareCommands();
            if(s.voxelOpaquePass)setVoxelOpaqueScene(s.voxelResources->opaqueScene());
        }
        reset.projection = s.camera->projectionMatrix;
        if (s.hdr) {
            s.camera->projectionMatrix = s.hdr->prepare(*s.camera,plan);
            s.stats.temporalHistory = s.hdr->usesHistory();
            s.stats.reflectionHistory = s.hdr->usesReflectionHistory();
        }
        if(s.voxelOpaquePass) {
            const auto& batch=s.voxelOpaqueScene;
            const bool sameFrame=batch.revision==plan.scene.snapshotRevision&&
                batch.contentRevision==plan.scene.contentRevision&&batch.tick==plan.scene.simulationTick;
            s.voxelShadowReady=sameFrame;
            if(!sameFrame)for(const auto& object:batch.objects)object.branch->submittedElsewhere(s.view->viewID,false);
            if(sameFrame)s.stats.voxelOpaque=s.voxelOpaquePass->prepare(batch,*s.view,s.device->deviceID);
            else s.stats.voxelOpaque=s.voxelOpaquePass->prepare({},*s.view,s.device->deviceID);
        }
        for (const auto& task : s.viewer->recordAndSubmitTasks)
            for (const auto& graph : task->commandGraphs) graph->reset();
        const auto stamp = vsg::ref_ptr<vsg::FrameStamp>(s.viewer->getFrameStamp());
        s.stats.frameSlotWaitMs=0.;
        s.stats.frameCompletionWaitMs=0.;
        Impl::Flight flight{s.submittedSerial+1,{},{}};
        if(s.voxelShadowReady) {
            flight.drawResources.reserve(s.voxelOpaqueScene.objects.size());
            for(const auto& object:s.voxelOpaqueScene.objects)
                if(object.resources)flight.drawResources.push_back(object.resources);
        }
        for (const auto& task : s.viewer->recordAndSubmitTasks) {
            auto fence=task->fence();
            if(fence&&fence->hasDependencies()) {
                const auto waiting=Clock::now();
                check(fence->wait(UINT64_MAX),"wait for reusable frame slot");
                s.stats.frameSlotWaitMs+=elapsedMs(waiting);
                s.releaseFence(*fence);
            }
            const bool outputs=sync.acquired&&task->queue==s.device->getQueue(s.graphicsFamily);
            check(submitRecordedFrame(*task,*stamp,outputs?sync:PresentationSync{}), "viewport submission failed");
            if(outputs)sync={};
            if(fence&&fence->hasDependencies())flight.fences.push_back(fence);
        }
        if(s.voxelOpaquePass) {
            s.stats.voxelOpaque.recordedDraws=s.voxelOpaquePass->recordedDraws();
            s.stats.voxelOpaque.shadowDraws=s.voxelOpaquePass->shadowDraws();
        }
        ++s.submittedSerial;
        if(s.window)s.window->slotSerials[acquireSlot]=s.submittedSerial;
        s.submittedPlan=plan;
        const bool presents=plan.contains(FramePassId::Present);
        s.outputFrame.slot->state=presents?OutputImageState::Presented:
            s.outputFrame.copyTarget?OutputImageState::ReadbackSource:OutputImageState::Attachment;
        if(s.outputAttachments->lastUse)++s.stats.outputAttachmentFramesReused;
        s.outputAttachments->lastUse=s.submittedSerial;
        if(s.shadowAttachments&&plan.contains(FramePassId::ShadowDepth))s.shadowAttachments->lastUse=s.submittedSerial;
        s.flights.push_back(std::move(flight));
        if (s.hdr) {
            s.hdr->submitted();
            s.historyWriteSlot=plan.historyReadSlot();
        }

        if(presents) {
            if(sync.acquired)throw std::logic_error("no recording task consumed the acquired image");
            const auto result=s.window->presentQueue->present(s.window->swapchain->presentInfo(presentImage));
            if(result==VK_ERROR_OUT_OF_DATE_KHR)s.resizePending=true;
            else if(result!=VK_SUBOPTIMAL_KHR)check(result,"present native swapchain image");
        }
        s.stats.fenced = wait || capture;
        if (s.stats.fenced) {
            const auto waiting=Clock::now();
            check(s.viewer->waitForFences(0, UINT64_MAX), "viewport frame fence failed");
            s.stats.frameCompletionWaitMs=elapsedMs(waiting);
        }
        s.collectRetirements();
        if(s.hdr&&s.stats.fenced)s.hdr->readTimings(s.stats);
        s.stats.renderMs = elapsedMs(start);
        ++s.stats.serial;
        if (plan.contains(FramePassId::Readback)) s.readPixels(*capture);
        return s.viewer->active();
    } catch (...) {
        s.halted = true;
        throw;
    }
}

void VulkanSceneRenderer::requestCompile() { state_->compileRequested = true; }
void VulkanSceneRenderer::requestWindowResize(VkExtent2D requested) {
    auto& s=*state_;
    if(requested.width&&requested.height)s.requestedExtent=requested;
    s.resizePending=bool(s.window);
}
void VulkanSceneRenderer::clearMotionInstances() {
    auto& s=*state_;
    if(!s.hdr)return;
    s.hdr->setInstances({},false);
    s.hdr->stageObjects(*s.viewer,[this](auto obsolete){retireSceneResource(std::move(obsolete));});
    s.hdr->forgetPreviousObjects();
    s.hdr->invalidate();
}
void VulkanSceneRenderer::pollCompletedFrames() { state_->collectRetirements(); }
void VulkanSceneRenderer::retireMotionGeometry(std::span<const vsg::ref_ptr<vsg::VertexIndexDraw>> geometry) {
    if(state_->hdr&&!geometry.empty())retireSceneResource(state_->hdr->detachGeometry(geometry));
}
void VulkanSceneRenderer::invalidateHistory() { if (state_->hdr) state_->hdr->invalidate(); }
void VulkanSceneRenderer::setVoxelOpaqueScene(VoxelOpaqueScene scene) {
    auto& s=*state_;
    if(!s.voxelOpaquePass)return;
    for(const auto& object:s.voxelOpaqueScene.objects) {
        object.branch->submittedElsewhere(s.view->viewID,false);
        object.branch->shadowCastElsewhere(0,false);
    }
    s.voxelOpaqueScene=std::move(scene);
}
void VulkanSceneRenderer::addOutputOverlay(vsg::ref_ptr<vsg::Node> overlay)
{
    state_->outputOverlay->addChild(overlay);
    requestCompile();
}
void VulkanSceneRenderer::retireSceneResource(vsg::ref_ptr<vsg::Object> resource)
{
    if(!resource)return;
    auto& s=*state_;
    s.retirements.push_back({s.submittedSerial,std::move(resource)});
    ++s.stats.retiredResources;
    s.collectRetirements();
}
void VulkanSceneRenderer::retireLightingResource(vsg::ref_ptr<vsg::Object> resource,uint64_t contentRevision)
{
    if(!resource)return;
    auto& s=*state_;
    s.retirements.push_back({s.submittedSerial,std::move(resource),Impl::AttachmentKind::LocalLighting,contentRevision});
    ++s.stats.lightingGenerationsRetired;
    s.stats.lastLightingRetiredRevision=contentRevision;
    s.stats.lastLightingRetiredSerial=s.submittedSerial;
    s.collectRetirements();
}
SceneFrameExecutor* VulkanSceneRenderer::viewer() const { return state_->viewer.get(); }
vsg::Camera* VulkanSceneRenderer::camera() const { return state_->camera; }
vsg::View* VulkanSceneRenderer::view() const { return state_->view; }
vsg::Group* VulkanSceneRenderer::root() const { return state_->root; }
vsg::Group* VulkanSceneRenderer::sceneOverlay() const { return state_->overlay; }
vsg::Group* VulkanSceneRenderer::preRender() const { return state_->preRender; }
vsg::Group* VulkanSceneRenderer::environmentCompute() const { return state_->environmentCompute; }
vsg::Group* VulkanSceneRenderer::localLightingPass() const { return state_->localLighting; }
VoxelSceneResources& VulkanSceneRenderer::voxelSceneResources() {
    if(!state_->voxelResources)state_->voxelResources=std::make_unique<VoxelSceneResources>(*this);
    return *state_->voxelResources;
}
vsg::Window* VulkanSceneRenderer::sceneContext() const { return state_->context; }
uint32_t VulkanSceneRenderer::graphicsQueueFamily() const {return state_->graphicsFamily;}
uint32_t VulkanSceneRenderer::minimumPresentationImages() const {return state_->window?state_->window->swapchain->minImageCount():0;}
bool VulkanSceneRenderer::offscreen() const { return !state_->window; }
bool VulkanSceneRenderer::hdr() const { return bool(state_->hdr); }
vsg::ref_ptr<vsg::ImageView> VulkanSceneRenderer::sceneRadiance() const {
    return state_->hdr?state_->hdr->sceneRadiance():nullptr;
}
SceneFrameImages VulkanSceneRenderer::frameImages() const {
    return state_->hdr?state_->hdr->images():SceneFrameImages{};
}
bool VulkanSceneRenderer::supportsClusteredDraws() const { return state_->compute; }
const FrameStats& VulkanSceneRenderer::stats() const { return state_->stats; }
const FramePlan& VulkanSceneRenderer::lastFramePlan() const { return state_->submittedPlan; }

}
