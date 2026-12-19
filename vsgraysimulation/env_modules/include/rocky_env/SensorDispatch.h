#pragma once

#include <rocky_env/SensorDevice.h>
#include <span>
#include <array>
namespace vsgraysim::render { class VulkanRayScene; }

namespace rockyenv::sensor {

// One immutable descriptor generation. The caller retains its bound resources
// and this pass through completion of every submission using it.
class SensorDispatch {
public:
    struct Binding {
        uint32_t set, slot;
        VkDescriptorType type;
        VkDescriptorBufferInfo buffer{};
        VkDescriptorImageInfo image{};
    };
    SensorDispatch(SensorDevicePtr,std::span<const uint32_t> spirv,
                      std::span<const Binding>,uint32_t pushBytes=0);
    using RayCode=std::array<std::span<const uint32_t>,3>;
    SensorDispatch(SensorDevicePtr,const RayCode&,std::span<const Binding>,uint32_t pushBytes,
                   std::shared_ptr<vsgraysim::render::VulkanRayScene>);
    struct Graphics {
        VkRenderPass pass;
        VkSampleCountFlagBits samples;
        VkExtent2D extent;
        bool scene,additive;
        std::span<const uint32_t> vertex,fragment;
    };
    SensorDispatch(SensorDevicePtr,const Graphics&,std::span<const Binding>);
    void recordGraphics(VkCommandBuffer) const;
    ~SensorDispatch();
    SensorDispatch(const SensorDispatch&)=delete;
    SensorDispatch& operator=(const SensorDispatch&)=delete;
    void record(VkCommandBuffer,VkExtent3D,std::span<const std::byte> push={}) const;

private:
    void prepare(SensorDevicePtr,std::span<const Binding>,uint32_t,
                 std::shared_ptr<vsgraysim::render::VulkanRayScene>);
    struct State;
    std::unique_ptr<State> state_;
};
}
