#pragma once
#include <glm/glm.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <stdexcept>
#include <vector>

namespace vsgraysim::assets {
// Coordinates are local metres, UV origin at the lower left. Only colour
// channels carry an sRGB transfer function. PBR control values are linear.
enum class TextureEncoding { Data, Srgb };
struct Image {
    uint32_t width, height;
    TextureEncoding encoding;
    std::vector<uint8_t> rgba;
    Image(uint32_t w,uint32_t h,TextureEncoding e) : width(w),height(h),encoding(e) {
        if(!w||!h||w>16384||h>16384)throw std::invalid_argument("invalid model texture extent");
        rgba.resize(4ull*w*h);
    }
};
using ImagePtr=std::shared_ptr<const Image>;
struct Corner {
    glm::vec3 normal{}, emissive{};
    glm::vec2 uv{};
    glm::vec4 color{1,1,1,1}, tangent{};
    ImagePtr image, normalImage, mrImage, emissionImage, occlusionImage, specularImage;
    float metallic=0.f, roughness=.65f, alphaCutoff=-1.f, occlusionStrength=1.f;
    float normalScale=1.f, transmission=0.f, specularStrength=1.f;
    TextureEncoding baseEncoding=TextureEncoding::Srgb, emissionEncoding=TextureEncoding::Srgb;
    bool present=false, blend=false;
};

using CornerSink=std::function<void(const glm::dvec3&,const Corner&)>;
inline constexpr size_t maxCorners=6'000'000;
ImagePtr readImage(const std::string& path,TextureEncoding encoding);
bool supportsMesh(const std::string& path,bool includeObj=true);
void streamMesh(const std::string& path,const glm::dmat4& transform,const CornerSink& emit);
}
