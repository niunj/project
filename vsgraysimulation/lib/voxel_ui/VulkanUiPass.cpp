#include "VulkanUiPass.h"
#include <imgui.h>
#include <implot.h>
#include <backends/imgui_impl_vulkan.h>
#include <algorithm>
#include <filesystem>
#include <stdexcept>

namespace vsgraysim::render {
namespace {
struct Scope {
    ImGuiContext* previous=ImGui::GetCurrentContext();
    ImPlotContext* previousPlot=ImPlot::GetCurrentContext();
    Scope(ImGuiContext* ctx,ImPlotContext* plot) {
        ImGui::SetCurrentContext(ctx);
        ImPlot::SetCurrentContext(plot);
    }
    ~Scope(){
        ImGui::SetCurrentContext(previous);
        ImPlot::SetCurrentContext(previousPlot);
    }
};
}
struct VulkanUiPass::State {
    ImGuiContext* ctx=nullptr;
    ImPlotContext* plot=nullptr;
    std::chrono::steady_clock::time_point last{};
    bool initialized=false;
    ~State() {
        if(!ctx)return;
        Scope scope(ctx,plot);
        if(scope.previous==ctx)scope.previous=nullptr;
        if(scope.previousPlot==plot)scope.previousPlot=nullptr;
        if(initialized)ImGui_ImplVulkan_Shutdown();
        if(plot)ImPlot::DestroyContext(plot);
        ImGui::DestroyContext(ctx);
    }
};

VulkanUiPass::VulkanUiPass(const UiDevice& device,const std::string& font)
    :state_(std::make_unique<State>()) {
    Scope scope(nullptr,nullptr);
    IMGUI_CHECKVERSION();
    auto& s=*state_;
    s.ctx=ImGui::CreateContext();
    ImGui::SetCurrentContext(s.ctx);
    s.plot=ImPlot::CreateContext();
    ImPlot::SetCurrentContext(s.plot);
    auto& io=ImGui::GetIO();
    io.IniFilename=nullptr;
    io.LogFilename=nullptr;
    if(!font.empty()&&std::filesystem::is_regular_file(font))
        io.Fonts->AddFontFromFileTTF(font.c_str(),17.f,nullptr,io.Fonts->GetGlyphRangesChineseFull());
    ImGui::StyleColorsDark();
    auto& style=ImGui::GetStyle();
    style.WindowRounding=8;style.FrameRounding=5;style.WindowPadding={10,8};style.ItemSpacing={8,6};
    style.Colors[ImGuiCol_WindowBg]={.055f,.067f,.094f,.9f};
    style.Colors[ImGuiCol_Border]={.35f,.43f,.55f,.45f};
    ImGui_ImplVulkan_InitInfo info{};
    info.Instance=device.instance;info.PhysicalDevice=device.physical;info.Device=device.device;
    info.QueueFamily=device.family;info.Queue=device.queue;info.RenderPass=device.pass;
    info.MinImageCount=std::max(2u,device.minimumImages);
    info.ImageCount=std::max(info.MinImageCount,device.images);
    info.DescriptorPoolSize=16;
    info.MSAASamples=device.samples;
    info.CheckVkResultFn=[](VkResult r){if(r<0)throw std::runtime_error("ImGui Vulkan failure "+std::to_string(r));};
    s.initialized=ImGui_ImplVulkan_Init(&info);
    if(!s.initialized)throw std::runtime_error("ImGui Vulkan initialization failed");
    std::unique_lock<std::mutex> lock;
    if(device.queueMutex)lock=std::unique_lock<std::mutex>(*device.queueMutex);
    if(!ImGui_ImplVulkan_CreateFontsTexture())throw std::runtime_error("ImGui font upload failed");
}
VulkanUiPass::~VulkanUiPass()=default;

bool VulkanUiPass::input(const std::function<bool()>& event) {
    Scope scope(state_->ctx,state_->plot);
    return event();
}
void VulkanUiPass::record(VkCommandBuffer commands,VkExtent2D extent,double ratio,const std::function<void()>& draw) {
    if(!extent.width || !extent.height || !(ratio>0))return;
    auto& s=*state_;
    Scope scope(s.ctx,s.plot);
    auto& io=ImGui::GetIO();
    io.DisplaySize={float(extent.width/ratio),float(extent.height/ratio)};
    io.DisplayFramebufferScale={float(ratio),float(ratio)};
    const auto now=std::chrono::steady_clock::now();
    io.DeltaTime=s.last.time_since_epoch().count()?
        std::clamp(std::chrono::duration<float>(now-s.last).count(),.001f,.1f):1.f/60.f;
    s.last=now;
    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
    try {draw();}
    catch(...) {ImGui::EndFrame();throw;}
    ImGui::Render();
    ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(),commands);
}
}
