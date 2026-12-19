#include "../src/earth/VoxelModelVoxelizer.h"
#include "../src/earth/VoxelTerrain.h"
#include <vsgraysim/earth/EmissionEncoding.h>
#include <nlohmann/json.hpp>
#include <vsgraysim/core/DisplayAsset.h>
#include <vsg/utils/ComputeBounds.h>

#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace vsgraysim::earth;

namespace {
struct Workspace {
    fs::path path = fs::temp_directory_path() / ("voxel-mesh-formats-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Workspace() { fs::create_directory(path); }
    ~Workspace() { std::error_code error; fs::remove_all(path, error); }
};

void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
}

int main() {
    try {
        Workspace directory;
        {
            std::ofstream ply(directory.path / "cube.ply");
            ply << "ply\nformat ascii 1.0\nelement vertex 8\n"
                   "property float x\nproperty float y\nproperty float z\n"
                   "property uchar red\nproperty uchar green\nproperty uchar blue\n"
                   "element face 6\nproperty list uchar int vertex_indices\nend_header\n"
                   "0 0 0 255 0 0\n1 0 0 255 0 0\n1 1 0 255 0 0\n0 1 0 255 0 0\n"
                   "0 0 1 255 0 0\n1 0 1 255 0 0\n1 1 1 255 0 0\n0 1 1 255 0 0\n"
                   "4 0 3 2 1\n4 4 5 6 7\n4 0 1 5 4\n4 3 7 6 2\n4 0 4 7 3\n4 1 2 6 5\n";
        }
        VoxelModelConfig config;
        config.maxDimension = 16;
        const auto model = voxelizeFile((directory.path / "cube.ply").string(), config);
        require(model.terrain && model.terrain->occupiedCount() > 0, "Assimp PLY did not voxelize");
        require(bool(model.terrain->appearance()), "Assimp import lost surface data");
        config.sourceSurface = true;
        const auto uniform = voxelizeFile((directory.path / "cube.ply").string(), config);
        const auto& uniformAtlas = *uniform.terrain->appearance();
        require(uniformAtlas.patches.size() > 20 && uniformAtlas.rgba.size() == 800,
                "uniform source triangles did not reuse one material slot");
        require(uniform.terrain->occupancy() == model.terrain->occupancy(),
                "shared material source patches changed voxel occupancy");
        config.sourceSurface = false;
        {
            const std::array<float, 15> positions = {0,0,0, 2,0,0, 0,2,0, 0,0, 0.8f,0, 0,0.8f};
            std::ofstream bytes(directory.path / "triangle.bin", std::ios::binary);
            bytes.write(reinterpret_cast<const char*>(positions.data()), sizeof(positions));
        }
        {
            std::ofstream gltf(directory.path / "translated.gltf");
            gltf << R"({
              "asset":{"version":"2.0"},
              "extensionsUsed":["KHR_materials_emissive_strength"],
              "scene":0,
              "scenes":[{"nodes":[0]}],
              "nodes":[{"translation":[10,20,30],"children":[1]},{"mesh":0}],
              "meshes":[{"primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0}]}],
              "materials":[{
                "emissiveFactor":[1,0.25,0.03125],
                "extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":48.0}},
                "occlusionTexture":{"index":0,"strength":0.5},
                "pbrMetallicRoughness":{"baseColorFactor":[0,1,0,1],"metallicFactor":0.5,"roughnessFactor":0.25,
                  "metallicRoughnessTexture":{"index":0}}
              }],
              "textures":[{"source":0}],
              "images":[{"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAIAAAACCAIAAAD91JpzAAAAFklEQVR4nGNUcEhgYGBgYmBgYGBgAAAI6gDEJfpPsQAAAABJRU5ErkJggg=="}],
              "accessors":[
                {"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[2,2,0]},
                {"bufferView":1,"componentType":5126,"count":3,"type":"VEC2"}
              ],
              "bufferViews":[{"buffer":0,"byteLength":36,"target":34962},
                {"buffer":0,"byteOffset":36,"byteLength":24,"target":34962}],
              "buffers":[{"uri":"triangle.bin","byteLength":60}]
            })";
        }
        const auto gltf = voxelizeFile((directory.path / "translated.gltf").string(), config);
        require(gltf.terrain && gltf.occupiedCount > 0 && gltf.origin.x > 9 &&
                gltf.origin.y > 19 && gltf.origin.z > 29, "Assimp glTF node transform did not survive voxelization");
        require(bool(gltf.terrain->appearance()), "Assimp glTF lost the material");
        const auto hasPackedMaterial = [](const auto& output) {
            const auto& atlas = output.terrain->appearance()->mr_rgba;
            for (size_t i = 0; i < atlas.size(); i += 4) {
                if (atlas[i] == 144 && atlas[i + 1] == 16 && atlas[i + 2] == 48 && atlas[i + 3] == 255)
                    return true;
            }
            return false;
        };
        require(hasPackedMaterial(gltf), "Assimp glTF corner atlas lost packed material");
        const auto verifyRadiance=[](const VoxelTerrain& target) {
            require(target.hdrEmission,"floating-point lamp radiance did not survive voxel bake");
            for(size_t i=0;i<target.emissive_rgba.size();i+=4){
                const auto rgb=readEmission(target.emissive_rgba.data()+i,true);
                if(vsg::length(rgb-vsg::vec3(48,12,1.5f))<.01f)return;
            }
            throw std::runtime_error("packed lamp radiance was clipped or changed");
        };
        verifyRadiance(*gltf.terrain);
        config.sourceSurface = true;
        const auto clipped = voxelizeFile((directory.path / "translated.gltf").string(), config);
        require(hasPackedMaterial(clipped), "Assimp glTF clipped atlas lost packed material");
        // The replacement path is independent of renderer cache files and
        // leaves the authored units and voxel precision in force.
        const auto original = directory.path / "translated.gltf";
        auto preview=vsgraysim::readDisplayAsset(original.string(),{},true);
        require(bool(preview),"static glTF preview did not load without a reader plugin");
        vsg::ComputeBounds previewBounds;
        preview->accept(previewBounds);
        require(vsg::length(previewBounds.bounds.min-vsg::dvec3(10.,20.,30.))<1e-6 &&
                vsg::length(previewBounds.bounds.max-vsg::dvec3(12.,22.,30.))<1e-6,
                "static preview lost its node transform or axis convention");
        for (const char* legacy : {"archived.ive", "archived.osgb", "archived.vsgb"}) {
            const auto path=directory.path/legacy;
            const auto sidecar=path.string()+".native.gltf";
            std::filesystem::copy_file(original,sidecar);
            const auto migrated=voxelizeFile(path.string(),config);
            require(voxelMeshSourcePath(path.string())==sidecar && migrated.cellSize==clipped.cellSize &&
                    migrated.terrain->encodeVolume()==clipped.terrain->encodeVolume(),
                    "legacy replacement did not preserve the directly imported geometry and PBR channels");
        }
        config.sourceAtlasTile = 7;
        const auto compact = voxelizeFile((directory.path / "translated.gltf").string(), config);
        const auto& fullAtlas = *clipped.terrain->appearance();
        const auto& compactAtlas = *compact.terrain->appearance();
        require(compactAtlas.rgba.size() < fullAtlas.rgba.size() && hasPackedMaterial(compact),
                "compact source atlas did not retain packed material");
        require(compact.terrain->occupancy() == clipped.terrain->occupancy() &&
                compactAtlas.patches.size() == fullAtlas.patches.size(),
                "source atlas size changed voxel occupancy or surface ownership");
        const auto compactCheckpoint = compact.terrain->encodeVolume();
        const auto reopened = VoxelTerrain::decodeVolume(compactCheckpoint);
        verifyRadiance(*reopened);
        require(reopened->material_atlas_tile_texels == 7 &&
                reopened->indices() == compact.terrain->indices() &&
                reopened->triangleCells() == compact.terrain->triangleCells(),
                "atlas tile metadata did not survive a checkpoint with the original triangles");
        auto legacyCheckpoint = clipped.terrain->encodeVolume();
        legacyCheckpoint.at("surface_appearance").erase("atlas_tile_texels");
        const auto legacy = VoxelTerrain::decodeVolume(legacyCheckpoint);
        require(legacy->material_atlas_tile_texels == 10 &&
                legacy->imagery_uv == clipped.terrain->imagery_uv,
                "legacy atlas tile size was not recovered from its UV coordinates");
        try {
            voxelizeFile((directory.path / "missing.ive").string(), config);
            throw std::runtime_error("legacy IVE loaded without a converted asset");
        } catch (const std::runtime_error& error) {
            require(std::string(error.what()).find("Convert legacy OSG/IVE") != std::string::npos,
                    "unconverted IVE should report migration instructions");
        }
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
