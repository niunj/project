/// Headless voxel-model state renderer.
///
/// Loads a mesh (obj/osgb/vsgb), voxelises it, applies damage/collapse, and
/// renders the voxel model at three stages to PPM images for visual review:
///   1. intact  — the original voxel model
///   2. damaged — after a blast crater
///   3. collapsed — after unsupported voxels have fallen
///
/// Usage:
///   voxel_model_states --model models/Bunker/Bunker.obj --out DIR [--size N]

#include "../../src/earth/VoxelTerrainPhysics.h"
#include "../../src/earth/VoxelModelVoxelizer.h"
#include <vsgraysim/earth/NativeVoxelPublication.h>
#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace vsgraysim::earth;
using namespace vsgraysim::render;

int main(int argc, char** argv) try {
    std::string modelPath = "models/Bunker/Bunker.obj";
    std::string outDir = "/tmp/voxel_model_states";
    int maxDim = 64;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto val = [&](const char* d){ return i+1<argc ? argv[++i] : d; };
        if (a=="--model") modelPath = val(modelPath.c_str());
        else if (a=="--out") outDir = val(outDir.c_str());
        else if (a=="--size") maxDim = std::stoi(val("64"));
    }
    fs::create_directories(outDir);
    const auto model=voxelizeFile(modelPath,VoxelModelConfig{.maxDimension=maxDim,.sourceSurface=true});
    const auto span=glm::dvec3(model.nx,model.ny,model.nz)*model.cellSize;
    const auto centre=model.origin+span*.5;
    const float radius=float(glm::length(span)*.8);
    const NativeVec3 target{float(centre.x),float(centre.y),float(centre.z)};
    const NativeVec3 eye{target[0]+radius,target[1]+radius*.7f,target[2]+radius};
    auto view=nativePerspectiveView(eye,target,.81f,800.f/500.f,radius*.01f,radius*4.f);
    NativeVoxelRenderer renderer({800,500});
    std::cerr<<"device: "<<renderer.deviceName()<<", occupied cells: "<<model.occupiedCount<<'\n';
    VoxelTerrainPhysics physics(model.terrain);
    NativeVoxelPublication publication;
    uint64_t revision=0;
    const auto capture=[&](const char* name,std::shared_ptr<const VoxelTerrain> volume) {
        auto snapshot=std::make_shared<VoxelSceneSnapshot>();
        snapshot->contentRevision=snapshot->revision=++revision;
        auto& object=snapshot->objects["model"];
        object.id="model";
        object.role="target";
        object.volume=std::move(volume);
        object.provenance={{"type","volume"}};
        object.material=nlohmann::json::object();
        // Pin the authoritative lattice for each state, with no temporal carry-over.
        const auto& scene=publication.update(snapshot,object.id);
        renderer.resetHistory();
        const auto rgb=nativeSrgbPreview(renderer.render(scene,view),1.f);
        const auto file=fs::path(outDir)/name;
        std::ofstream output(file,std::ios::binary);
        output.exceptions(std::ios::failbit|std::ios::badbit);
        output<<"P6\n800 500\n255\n";
        output.write(reinterpret_cast<const char*>(rgb.data()),rgb.size());
        output.close();
        std::cerr<<"wrote "<<file<<'\n';
    };
    capture("1-intact.ppm",model.terrain);
    const auto removed=physics.damage({{centre.x,centre.y,centre.z},{0,-1,0},500.});
    std::cerr<<"damage removed "<<removed<<" voxels\n";
    capture("2-damaged.ppm",physics.commit());
    const auto moved=physics.collapse();
    std::cerr<<"collapse moved "<<moved<<" voxels\n";
    capture("3-collapsed.ppm",physics.commit());
    return 0;
} catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << '\n'; return 1;
}
