#pragma once
#include <glm/glm.hpp>
#include <cstdint>
#include <stdexcept>
#include <memory>
#include <string>
#include <vector>
namespace rockyenv::sensor {
// Simulation publishes a typed, immutable local-space mesh. No renderer
// nodes, device objects or mutable command state cross the worker boundary.
struct SensorMesh {
    std::vector<glm::vec3> positions;
    std::vector<glm::vec2> thermal,uv;
    std::vector<uint32_t> material,slot,indices;
    // xyz local surface normal; w optional 1 + steady surface temperature rise in K.
    std::vector<glm::vec4> normals;
    void validate() const {
        const size_t n=positions.size();
        if(!n||n>UINT32_MAX||thermal.size()!=n||material.size()!=n||
           (!uv.empty()&&uv.size()!=n)||(!slot.empty()&&slot.size()!=n)||
           (!normals.empty()&&normals.size()!=n)||indices.empty()||
           indices.size()>UINT32_MAX||indices.size()%3)
            throw std::invalid_argument("inconsistent sensor mesh attributes");
        for(auto i:indices)if(i>=n)throw std::out_of_range("sensor mesh index");
    }
};
struct SensorTexture {
    uint32_t width,height;
    std::vector<glm::u8vec4> pixels;
    SensorTexture(uint32_t w,uint32_t h):width(w),height(h),pixels(size_t(w)*h,glm::u8vec4(255)) {}
    auto& operator()(uint32_t x,uint32_t y){return pixels[size_t(y)*width+x];}
    const auto& operator()(uint32_t x,uint32_t y) const{return pixels[size_t(y)*width+x];}
};
struct SensorTextures {
    std::vector<std::shared_ptr<const SensorTexture>> layers;
    std::vector<glm::vec4> slotData;
};
struct SceneResourceStats {
        uint32_t geometryBuilds = 0;   ///< 池 build 次数 (验收: =1)
        uint64_t envSetCalls = 0;      ///< setEnv 转发次数 (含去重前)
        uint64_t envDirtyCount = 0;    ///< 实际触发上传次数 (验收: ≈帧数, 非帧数×链数)
        uint32_t lutTextures = 0;      ///< LUT 纹理构建数 (按波段去重后)
        uint32_t accelerationBuilt=0,accelerationReused=0;
        uint64_t accelerationTrianglesBuilt=0;
        double accelerationHostMs=0,accelerationSubmitMs=0;
        bool textureArrayReused=false;
    };
struct SceneInstance {
    std::string id;
    std::shared_ptr<const SensorMesh> geometry;
    glm::dmat4 transform{1.};
    bool visible=true;
    // Nonzero only for immutable submeshes sharing their owning object's pose.
    uint32_t geometryPart=0;
    // Optional immutable identity for the exact triangle layout, independent
    // of transforms, shading attributes and packed buffer offsets.
    std::shared_ptr<const void> topology;
};
/// GPU layout, shared with gbuffer_compute.comp. Geometry stays mesh-local.
struct GpuSceneInstance {
    glm::mat4 objectToWorld,worldToObject;
    glm::uvec4 meta; // BVH root, visibility, triangle base, reserved
};
struct GpuBvhNode {
    glm::vec4 lo,hi;
    glm::uvec4 links; // left, right, primitive offset, primitive count (leaf)
};
static_assert(sizeof(GpuSceneInstance)==144 && sizeof(GpuBvhNode)==48,"GPU scene ABI");

}
