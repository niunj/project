#pragma once

// Legacy display adapter. Simulation snapshots and native publications do not
// own graph nodes or GPU draw state.
#include <vsgraysim/earth/VoxelScene.h>
#include <vsg/nodes/Group.h>
#include <vsg/nodes/MatrixTransform.h>

namespace rockyenv { struct CloudGpuResources; }
namespace vsgraysim::earth {
class SurfaceClusterDisplay;
struct VoxelSceneDisplay {
    vsg::ref_ptr<vsg::Group> node;
    std::map<std::string,vsg::ref_ptr<vsg::MatrixTransform>> placements;
    struct Drawing {
        EarthSurfaceSnapshotPtr source;
        vsg::vec4 tint;
        vsg::ref_ptr<vsg::Node> node;
        bool externalLighting=false,terrain=false;
        uint64_t geometryRevision=0;
        bool uniformTint=false;
        GlassSlab glassSlab;
    };
    std::map<std::string,Drawing> drawings;
    struct InstanceDrawing {
        EarthSurfaceSnapshotPtr source;
        vsg::vec4 tint;
        std::vector<std::string> members;
        std::vector<vsg::dmat4> poses;
        vsg::ref_ptr<vsg::Node> node;
        vsg::ref_ptr<vsg::vec3Array> visibility;
    };
    std::map<std::string,InstanceDrawing> instances;
    std::shared_ptr<const rockyenv::CloudGpuResources> skyLighting;
    std::optional<size_t> contextDrawable;
    std::shared_ptr<SurfaceClusterDisplay> clusters;
    size_t reusedDrawings=0,builtDrawings=0;
    size_t stagedTextureBytes=0,reusedTextureBytes=0;
    std::vector<std::string> compiledObjects;
    double incrementalCompileMs=0.;
    uint64_t contentRevision=0;
    void sync(const VoxelSceneSnapshot&);
};
VoxelSceneDisplay makeVoxelSceneDisplay(const VoxelSceneSnapshot&,const VoxelSceneDisplay* reuse=nullptr,
    bool externalOceanLighting=false,std::shared_ptr<const rockyenv::CloudGpuResources> skyLighting={},
    bool streamedMaterial=false);
}
