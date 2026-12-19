#pragma once
#include <vulkan/vulkan.h>
#include <memory>
#include <functional>
#include <span>
#include <array>

namespace vsgraysim::render {
// All input spans are consumed synchronously. Only immutable BLAS storage is
// shared across scene revisions. A device lease outlives every cached handle.
class VulkanRayScene {
public:
    struct Mesh;
    struct Input {
        std::span<const std::byte> xyz;
        std::span<const uint32_t> indices;
        VkAccelerationStructureInstanceKHR instance{};
        std::shared_ptr<const Mesh> reuse;
    };
    VulkanRayScene(VkPhysicalDevice,VkDevice,std::shared_ptr<const void> lease,
                   uint32_t family,const std::function<void(VkCommandBuffer)>& submitAndWait,std::span<const Input>);
    ~VulkanRayScene();
    std::shared_ptr<const Mesh> mesh(size_t) const;
    VkDevice device() const;
    VkAccelerationStructureKHR handle() const;
    // Only after retirement of the previous consumers. No topology changes.
    void setPose(size_t,const VkTransformMatrixKHR&,bool visible);
    void recordRefit(VkCommandBuffer) const;
private:
    struct State;
    std::unique_ptr<State> s;
};

// One raygen, one miss and one triangles closest-hit shader, entry "main".
class VulkanRayKernel {
public:
    VulkanRayKernel(VkPhysicalDevice,VkDevice,VkPipelineLayout,
                    const std::array<std::span<const uint32_t>,3>&);
    ~VulkanRayKernel();
    void trace(VkCommandBuffer,uint32_t width,uint32_t height) const;
private:
    struct State;
    std::unique_ptr<State> s;
};
}
