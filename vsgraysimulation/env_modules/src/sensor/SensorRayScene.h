#pragma once
#include <rocky_env/SensorSubmission.h>
#include <VulkanRayScene.h>
#include <glm/glm.hpp>

namespace rockyenv::sensor {
using RayScene=vsgraysim::render::VulkanRayScene;
inline VkTransformMatrixKHR rayTransform(const glm::dmat4& m) {
    VkTransformMatrixKHR out{};
    for(int r=0;r<3;++r)for(int c=0;c<4;++c)out.matrix[r][c]=float(m[c][r]);
    return out;
}
inline std::shared_ptr<RayScene> buildRayScene(const SensorDevicePtr& host,std::span<const RayScene::Input> geometry) {
    SensorSubmission submit(host);
    return std::make_shared<RayScene>(host->physical(),host->vk(),host,host->queueFamily(),
        [&](VkCommandBuffer command){submit.run(command);},geometry);
}
}
