#include <vsgraysim/asset_runtime/File.h>
#include "AssetStream.h"

#include <assimp/Importer.hpp>
#include <assimp/GltfMaterial.h>
#include <assimp/material.h>
#include <assimp/postprocess.h>
#include <assimp/scene.h>
#include <cstring>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <map>
#include <memory>
#include <stdexcept>
#include <string_view>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace vsgraysim::assets {
namespace {
constexpr unsigned maxPixels = 16'777'216;

bool validImage(unsigned width, unsigned height) {
    return width && height && uint64_t(width) * height <= maxPixels;
}

ImagePtr decodeTexture(const std::string& path, const aiTexture* embedded, TextureEncoding format) {
    const auto makeImage = [format](unsigned w, unsigned h) {
        return std::make_shared<Image>(w,h,format);
    };
    if (embedded && embedded->mHeight) {
        if (!validImage(embedded->mWidth, embedded->mHeight)) return {};
        auto data = makeImage(embedded->mWidth, embedded->mHeight);
        for (unsigned y = 0; y < embedded->mHeight; ++y) {
            for (unsigned x = 0; x < embedded->mWidth; ++x) {
                const auto& texel = embedded->pcData[y * embedded->mWidth + x];
                auto* out=data->rgba.data()+4ull*((embedded->mHeight-1-y)*embedded->mWidth+x);
                out[0]=texel.r; out[1]=texel.g; out[2]=texel.b; out[3]=texel.a;
            }
        }
        return data;
    }
    const auto* bytes = embedded ? reinterpret_cast<const stbi_uc*>(embedded->pcData) : nullptr;
    const auto size = embedded ? embedded->mWidth : 0u;
    if (size > 128u * 1024u * 1024u) return {};
    int width = 0, height = 0, channels = 0;
    const int readable = bytes ? stbi_info_from_memory(bytes, size, &width, &height, &channels)
                              : stbi_info(path.c_str(), &width, &height, &channels);
    if (!readable || !validImage(width, height)) return {};
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(
        bytes ? stbi_load_from_memory(bytes, size, &width, &height, &channels, STBI_rgb_alpha)
              : stbi_load(path.c_str(), &width, &height, &channels, STBI_rgb_alpha), stbi_image_free);
    if (!pixels || !validImage(width, height)) return {};
    auto data = makeImage(width, height);
    const auto stride=4ull*width;
    for (int y=0; y<height; ++y)
        std::memcpy(data->rgba.data()+stride*(height-1-y),pixels.get()+stride*y,stride);
    return data;
}

struct Material {
    glm::vec4 diffuse{1, 1, 1, 1};
    glm::vec3 emission{};
    float metal = 0;
    float roughness = .65f, occlusionStrength = 1.f;
    float normalScale = 1.f, transmission = 0.f, specularStrength = 1.f;
    ImagePtr albedo, normal, metallicRoughness, emissionMap, occlusion, specular;
    bool blend = false;
    float alphaCutoff = -1.f;
};

class MeshReader {
public:
    MeshReader(const aiScene& scene, std::filesystem::path directory, bool gltf, const glm::dmat4& conversion)
        : scene_(scene), directory_(std::move(directory)), gltf_(gltf), conversion_(conversion),
          normalConversion_(glm::transpose(glm::inverse(conversion))) {
        materials_.reserve(scene_.mNumMaterials);
        for (unsigned index = 0; index < scene_.mNumMaterials; ++index) {
            materials_.push_back(readMaterial(*scene_.mMaterials[index]));
        }
    }

    size_t count() const { return corners; }
    void append(const aiNode& node, const aiMatrix4x4& parent, const CornerSink& emit, unsigned depth = 0) {
        if (depth > 256) throw std::runtime_error("Assimp scene hierarchy exceeds 256 levels");
        const auto world = parent * node.mTransformation;
        for (unsigned index = 0; index < node.mNumMeshes; ++index) {
            appendMesh(*scene_.mMeshes[node.mMeshes[index]], world, emit);
        }
        for (unsigned index = 0; index < node.mNumChildren; ++index) {
            append(*node.mChildren[index], world, emit, depth + 1);
        }
    }

private:
    ImagePtr texture(const aiMaterial& material, aiTextureType type, TextureEncoding format) {
        aiString source;
        unsigned uvSet = 0;
        if (material.GetTexture(type, 0, &source, nullptr, &uvSet) != AI_SUCCESS || uvSet != 0) return {};
        const std::string name = source.C_Str();
        auto [entry, inserted] = images_.try_emplace({name, format});
        if (inserted) {
            std::string localName = name;
            std::replace(localName.begin(), localName.end(), '\\', '/');
            const auto path=(directory_ / localName).string();
            const auto* embedded=scene_.GetEmbeddedTexture(name.c_str());
            entry->second = embedded?decodeTexture(path,embedded,format):readImage(path,format);
        }
        return entry->second;
    }

    Material readMaterial(const aiMaterial& source) {
        Material output;
        aiColor4D color;
        if (source.Get(AI_MATKEY_BASE_COLOR, color) == AI_SUCCESS ||
            source.Get(AI_MATKEY_COLOR_DIFFUSE, color) == AI_SUCCESS) {
            output.diffuse = glm::vec4(color.r, color.g, color.b, color.a);
        }
        aiColor3D emission;
        if (source.Get(AI_MATKEY_COLOR_EMISSIVE, emission) == AI_SUCCESS) {
            output.emission = {emission.r, emission.g, emission.b};
        }
        if(gltf_) {
            float strength=1.f;
            source.Get(AI_MATKEY_EMISSIVE_INTENSITY,strength);
            if(std::isfinite(strength))output.emission*=std::max(0.f,strength);
            source.Get(AI_MATKEY_TRANSMISSION_FACTOR,output.transmission);
            if(source.Get(AI_MATKEY_SPECULAR_FACTOR,strength)==AI_SUCCESS&&std::isfinite(strength)) {
                output.specularStrength=std::clamp(strength,0.f,1.f);
                output.specular=texture(source,aiTextureType_SPECULAR,TextureEncoding::Data);
            }
        }
        aiString alphaMode;
        if (source.Get(AI_MATKEY_GLTF_ALPHAMODE, alphaMode) == AI_SUCCESS) {
            const std::string_view mode = alphaMode.C_Str();
            output.blend = mode == "BLEND";
            if (mode == "MASK") {
                output.alphaCutoff = .5f;
                source.Get(AI_MATKEY_GLTF_ALPHACUTOFF, output.alphaCutoff);
            }
        } else {
            source.Get(AI_MATKEY_OPACITY, output.diffuse.a);
            output.blend = output.diffuse.a < 1.f;
        }
        source.Get(AI_MATKEY_METALLIC_FACTOR, output.metal);
        float shine = 0;
        if (source.Get(AI_MATKEY_ROUGHNESS_FACTOR, output.roughness) != AI_SUCCESS &&
            source.Get(AI_MATKEY_SHININESS, shine) == AI_SUCCESS) {
            output.roughness = std::clamp(std::sqrt(2.f / (std::max(shine, 0.f) + 2.f)), .08f, 1.f);
        }
        output.albedo = texture(source, aiTextureType_BASE_COLOR, TextureEncoding::Srgb);
        if (!output.albedo) output.albedo = texture(source, aiTextureType_DIFFUSE, TextureEncoding::Srgb);
        output.normal = texture(source, aiTextureType_NORMALS, TextureEncoding::Data);
        if(gltf_) source.Get(AI_MATKEY_GLTF_TEXTURE_SCALE(aiTextureType_NORMALS,0), output.normalScale);
        output.emissionMap = texture(source, aiTextureType_EMISSIVE, TextureEncoding::Srgb);
        if (!output.emissionMap)
            output.emissionMap = texture(source, aiTextureType_EMISSION_COLOR, TextureEncoding::Srgb);
        // Assimp's glTF importer records the packed green/blue texture in UNKNOWN.
        output.metallicRoughness = texture(source, aiTextureType_UNKNOWN, TextureEncoding::Data);
        if (gltf_) {
            output.occlusion = texture(source, aiTextureType_LIGHTMAP, TextureEncoding::Data);
            // The vendored importer also uses the texture-file key for strength.
            if (source.Get(AI_MATKEY_GLTF_TEXTURE_STRENGTH(aiTextureType_LIGHTMAP, 0),
                           output.occlusionStrength) != AI_SUCCESS)
                source.Get("$tex.file.strength", aiTextureType_LIGHTMAP, 0, output.occlusionStrength);
            output.occlusionStrength = std::isfinite(output.occlusionStrength) ?
                std::clamp(output.occlusionStrength, 0.f, 1.f) : 1.f;
        }
        return output;
    }

    void appendMesh(const aiMesh& mesh, const aiMatrix4x4& world, const CornerSink& emit) {
        if (!(mesh.mPrimitiveTypes & aiPrimitiveType_TRIANGLE)) return;
        constexpr auto vertexBudget = maxCorners;
        if (mesh.mNumFaces > (vertexBudget - corners) / 3 || mesh.mNumVertices > vertexBudget)
            throw std::runtime_error("Assimp import exceeds the triangle or vertex budget");

        aiMatrix3x3 normalMatrix(world);
        const float determinant = normalMatrix.Determinant();
        if (!std::isfinite(determinant) || std::abs(determinant) < 1.e-20f)
            throw std::runtime_error("Assimp mesh has a singular transform");
        normalMatrix.Inverse().Transpose();
        const aiMatrix3x3 linear(world);
        const bool hasNormals=mesh.HasNormals();
        const bool hasTangents=hasNormals && mesh.HasTangentsAndBitangents();
        const bool hasUV=mesh.HasTextureCoords(0);
        const bool hasColors=mesh.HasVertexColors(0);

        const auto& material=materials_.at(mesh.mMaterialIndex);
        Corner common;
        common.color=material.diffuse;
        common.emissive=material.emission;
        common.metallic=material.metal;
        common.roughness=material.roughness;
        common.specularStrength=material.specularStrength;
        common.blend=material.blend;
        common.alphaCutoff=material.alphaCutoff;
        common.present=true;
        if (std::isfinite(material.normalScale)) common.normalScale=material.normalScale;
        if (std::isfinite(material.transmission)) common.transmission=std::clamp(material.transmission,0.f,1.f);
        if (hasUV) {
            common.image=material.albedo;
            common.normalImage=material.normal;
            common.mrImage=material.metallicRoughness;
            common.occlusionImage=material.occlusion;
            common.specularImage=material.specular;
            if (common.occlusionImage) common.occlusionStrength=material.occlusionStrength;
            common.emissionImage=material.emissionMap;
        }

        struct Vertex {
            glm::dvec3 position{};
            glm::vec3 normal{};
            glm::vec4 tangent{}, color{1,1,1,1};
            glm::vec2 uv{};
        };
        std::vector<Vertex> vertices(mesh.mNumVertices);
        for (unsigned i=0; i<mesh.mNumVertices; ++i) {
            auto& vertex=vertices[i];
            const auto p=world*mesh.mVertices[i];
            vertex.position=glm::dvec3(conversion_*glm::dvec4(p.x,p.y,p.z,1.));
            if (hasNormals) {
                const auto n=(normalMatrix*mesh.mNormals[i]).NormalizeSafe();
                const auto mapped=normalConversion_*glm::dvec4(n.x,n.y,n.z,0.);
                const glm::vec3 direction(mapped);
                const float length=glm::length(direction);
                if(length>0.f)vertex.normal=direction*(1.f/length);
                if (hasTangents) {
                    const auto t=(linear*mesh.mTangents[i]).NormalizeSafe();
                    const auto b=linear*mesh.mBitangents[i];
                    const auto axis=conversion_*glm::dvec4(t.x,t.y,t.z,0.);
                    vertex.tangent=glm::vec4(float(axis.x),float(axis.y),float(axis.z),((n^t)*b)<0.f?-1.f:1.f);
                }
            }
            if (hasUV) vertex.uv=glm::vec2(mesh.mTextureCoords[0][i].x,mesh.mTextureCoords[0][i].y);
            if (hasColors) {
                const auto& color=mesh.mColors[0][i];
                vertex.color=glm::vec4(color.r,color.g,color.b,color.a);
            }
        }

        const unsigned second=determinant<0 ? 2 : 1;
        for (unsigned face=0; face<mesh.mNumFaces; ++face) {
            const auto& triangle=mesh.mFaces[face];
            if (triangle.mNumIndices!=3) throw std::runtime_error("Assimp produced a non-triangle face");
            for (unsigned corner : {0u,second,3-second}) {
                const auto& vertex=vertices.at(triangle.mIndices[corner]);
                auto attributes=common;
                attributes.normal=vertex.normal;
                attributes.tangent=vertex.tangent;
                attributes.uv=vertex.uv;
                if (hasColors) for (int c=0; c<4; ++c) attributes.color[c]*=vertex.color[c];
                if (!std::isfinite(glm::length(vertex.position))) throw std::invalid_argument("nonfinite voxel model vertex");
                emit(vertex.position,attributes);
                ++corners;
            }
        }
    }

    size_t corners=0;
    const aiScene& scene_;
    std::filesystem::path directory_;
    bool gltf_;
    std::vector<Material> materials_;
    std::map<std::pair<std::string, TextureEncoding>, ImagePtr> images_;
    glm::dmat4 conversion_, normalConversion_;
};
}

ImagePtr readImage(const std::string& path,TextureEncoding encoding) {
    std::error_code error;
    if(!std::filesystem::is_regular_file(path,error))return {};
    const asset::File file(path);
    // Preserve the optional texture fallback. A decoding failure is retryable.
    struct Unreadable {};
    try {
        return asset::Cache::shared().load<Image>(
            file.key(asset::Kind::Texture,encoding==TextureEncoding::Srgb?"rgba8/srgb":"rgba8/linear"),
            [&]{
                auto image=decodeTexture(path,nullptr,encoding);
                if(!image)throw Unreadable{};
                file.verify();
                return image;
            },[](const Image& image){return sizeof(image)+image.rgba.capacity();});
    } catch(const Unreadable&) {return {};}
}

bool supportsMesh(const std::string& path,bool includeObj) {
    auto ext=std::filesystem::path(path).extension().string();
    std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return std::tolower(c);});
    return ext==".gltf" || ext==".glb" || ext==".fbx" || ext==".dae" ||
           ext==".ply" || ext==".stl" || ext==".3ds" || (includeObj && ext==".obj");
}

void streamMesh(const std::string& path,const glm::dmat4& conversion,const CornerSink& emit) {
    if (!emit || !supportsMesh(path)) throw std::invalid_argument("invalid model sink or unsupported format: "+path);
    Assimp::Importer importer;
    const auto* scene = importer.ReadFile(path, aiProcess_Triangulate | aiProcess_SortByPType | aiProcess_ValidateDataStructure);
    if (!scene || !scene->mRootNode) {
        throw std::runtime_error("Assimp could not load model " + path + ": " + importer.GetErrorString());
    }
    const auto file = std::filesystem::path(path);
    auto extension = file.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(), [](unsigned char ch) { return std::tolower(ch); });
    MeshReader reader(*scene,file.parent_path(),extension==".gltf" || extension==".glb",conversion);
    reader.append(*scene->mRootNode,{},emit);
    if (!reader.count()) throw std::runtime_error("Assimp model has no triangle geometry: "+path);
}
}
