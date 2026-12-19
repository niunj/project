#include <vsgraysim/core/DisplayAsset.h>
#include "../../lib/voxel_assets/AssetStream.h"
#include <vsg/all.h>
#include <cstring>
#include <unordered_map>

namespace vsgraysim {
namespace {
vsg::ref_ptr<vsg::Data> toTexture(const assets::ImagePtr& image) {
    if (!image) return {};
    const auto format = image->encoding == assets::TextureEncoding::Srgb ?
            VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
    auto pixels = vsg::ubvec4Array2D::create(image->width, image->height, vsg::Data::Properties{format});
    std::memcpy(pixels->data(), image->rgba.data(), image->rgba.size());
    return pixels;
}
struct Vertex {
    vsg::vec3 position, normal;
    vsg::vec2 uv;
    vsg::vec4 color;
};
}

vsg::ref_ptr<vsg::Data> readDisplayTexture(const std::string& file) {
    return toTexture(assets::readImage(file, assets::TextureEncoding::Srgb));
}

vsg::ref_ptr<vsg::Node> readDisplayAsset(const std::string& file,
        vsg::ref_ptr<const vsg::Options> options, bool doubleSided) {
    if (!assets::supportsMesh(file)) return vsg::read_cast<vsg::Node>(file, options);
    const auto path = vsg::findFile(file, options);
    if (!path) return {};
    auto result = vsg::Group::create();
    auto builder = vsg::Builder::create();
    if (options) builder->options = vsg::Options::create(*options);
    std::unordered_map<assets::ImagePtr, vsg::ref_ptr<vsg::Data>> images;
    std::vector<Vertex> batch;
    assets::ImagePtr image;
    bool blend = false;
    const auto flush = [&] {
        if (batch.empty()) return;
        const auto n = static_cast<uint32_t>(batch.size());
        auto positions = vsg::vec3Array::create(n);
        auto normals = vsg::vec3Array::create(n);
        auto uv = vsg::vec2Array::create(n);
        auto colors = vsg::vec4Array::create(n);
        auto indices = vsg::uintArray::create(n);
        for (uint32_t i = 0; i < n; ++i) {
            (*positions)[i] = batch[i].position;
            (*normals)[i] = batch[i].normal;
            (*uv)[i] = batch[i].uv;
            (*colors)[i] = batch[i].color;
            (*indices)[i] = i;
        }
        vsg::StateInfo state;
        state.instance_colors_vec4 = false;
        state.two_sided = doubleSided;
        state.blending = blend;
        if (image) {
            auto [slot, inserted] = images.try_emplace(image);
            if (inserted) slot->second = toTexture(image);
            state.image = slot->second;
        }
        auto group = builder->createStateGroup(state);
        auto draw = vsg::VertexIndexDraw::create();
        draw->assignArrays({positions, normals, uv, colors});
        draw->assignIndices(indices);
        draw->indexCount = n;
        draw->instanceCount = 1;
        group->addChild(draw);
        result->addChild(group);
        batch.clear();
    };
    try {
        assets::streamMesh(path.string(), glm::dmat4(1.), [&](const glm::dvec3& p, const assets::Corner& c) {
            if (batch.size() % 3 == 0) {
                if (image != c.image || blend != c.blend || batch.size() >= 65535) flush();
                image = c.image;
                blend = c.blend;
            }
            batch.push_back({{float(p.x), float(p.y), float(p.z)}, {c.normal.x, c.normal.y, c.normal.z},
                             {c.uv.x, image ? 1.f - c.uv.y : c.uv.y}, {c.color.r,c.color.g,c.color.b,c.color.a}});
            if (batch.size() % 3 == 0) {
                Vertex* v = batch.data() + batch.size() - 3;
                auto face = vsg::cross(v[1].position - v[0].position, v[2].position - v[0].position);
                if (vsg::length(face) > 0.f)
                    for (int i = 0; i < 3; ++i)
                        if (vsg::length(v[i].normal) == 0.f) v[i].normal = vsg::normalize(face);
            }
        });
        flush();
    } catch (const std::exception& error) {
        vsg::warn("Preview import failed: ", file, " ", error.what());
        return {};
    }
    return result;
}
}
