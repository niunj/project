#pragma once

#include <memory>
#include <map>
#include <string>
#include <vector>
#include <vsg/app/Camera.h>
#include <vsg/nodes/VertexIndexDraw.h>
#include <vsg/nodes/Group.h>
#include <vsg/state/Buffer.h>

namespace vsgraysim::earth {
struct VoxelSceneDisplay;

/// Visual-only cache of the current, already published surface meshes.
class SurfaceClusterDisplay {
public:
    using TerrainPages = std::map<std::string, std::vector<vsg::ref_ptr<vsg::VertexIndexDraw>>>;
    struct IndirectDraws {
        vsg::ref_ptr<vsg::Buffer> buffer;
        uint32_t count=0;
        uint32_t parentCount=0;
        uint64_t sourceTriangles=0, lowerLodTriangles=0, packedTriangles=0;
        bool terrainPage=false;
        size_t terrainPages=0;
    };
    struct TerrainBatchStats {
        uint64_t budgetBytes=0, activeBytes=0, liveBytes=0, peakBytes=0, uploadBytes=0;
        size_t pages=0, fallbackPages=0, mergedDraws=0, reusedGroups=0, rebuiltGroups=0;
        size_t uploadedPages=0, patchedGroups=0, allocatedGroups=0;
        size_t lodCandidates=0, coarsePages=0;
        uint64_t lodSourceTriangles=0, lodSelectedTriangles=0;
        double maxLodErrorPixels=0.;
    };
    static constexpr uint64_t defaultTerrainBatchBudget=64ull*1024*1024;
    static std::shared_ptr<SurfaceClusterDisplay> prepare(VoxelSceneDisplay&,const SurfaceClusterDisplay*,vsg::Device&,
        uint32_t viewId,const TerrainPages& terrainPages={},bool mergeTerrain=true,
        uint64_t budgetBytes=defaultTerrainBatchBudget,bool terrainLod=false);
    ~SurfaceClusterDisplay();
    vsg::ref_ptr<vsg::Group> commands() const;
    vsg::ref_ptr<vsg::Group> newBatchCommands() const;
    bool update(const VoxelSceneDisplay&,const vsg::dmat4& chart,const vsg::Camera&,float errorPixels,uint64_t renderedFrames);
    std::vector<IndirectDraws> indirectDraws() const;
    vsg::ref_ptr<vsg::Node> terrainPageDraw(const std::string& owner,size_t page) const;
    void selectTerrainLod(const VoxelSceneDisplay&,const vsg::dmat4& chart,const vsg::Camera&,float errorPixels);
    vsg::ref_ptr<vsg::VertexIndexDraw> selectedTerrainLod(const std::string& owner,size_t page) const;
    size_t reusedTerrainPages() const;
    TerrainBatchStats terrainBatchStats() const;

private:
    SurfaceClusterDisplay();
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
