#pragma once
#include <vsgraysim/render/SceneFrameExecutor.h>

#include <array>
#include <vsgraysim/render/DevicePageBudget.h>
#include <vsgraysim/render/VulkanTexturePagePool.h>
#include <vsg/state/ImageInfo.h>
#include <functional>
#include <future>
#include <memory>
#include <vector>
#include <vsg/maths/box.h>
#include <vsg/maths/mat4.h>
#include <vsg/nodes/Group.h>
#include <vsg/nodes/StateGroup.h>
#include <vsg/nodes/VertexIndexDraw.h>

namespace vsg { class Camera;  }
namespace vsgraysim::earth { class EarthSurfaceSnapshot; class TerrainCloudShadow; }
namespace vsgraysim::render {

class VulkanGeometryPagePool;

/// Exact canonical blocks for incremental terrain publication. All blocks
/// share the terrain material. An unchanged block retains its VSG buffers.
struct TerrainGeometryPages {
    TerrainGeometryPages(vsg::ref_ptr<vsg::VertexIndexDraw>,const earth::EarthSurfaceSnapshot&,
                         const TerrainGeometryPages* previous);
    vsg::ref_ptr<vsg::Group> node = vsg::Group::create();
    std::vector<vsg::ref_ptr<vsg::VertexIndexDraw>> draws;
    // Addressed by the owning terrain resource ID and canonical block index.
    std::vector<uint64_t> versions;
    size_t reused=0, rebuilt=0;
};

/// Viewport-local geometry and imagery residency for a static georeferenced terrain draw.
/// Geometry pages retain the published draw's chart and UVs.
class TerrainDisplayPages {
public:
    struct Stats {
        size_t visible = 0, resident = 0, loads = 0, evictions = 0;
        size_t reusedResident = 0;
        size_t residentBytes = 0, originalBytes = 0;
        size_t textureBytes = 0, originalTextureBytes = 0, textureLoads = 0, textureEvictions = 0;
    };

    TerrainDisplayPages(vsg::ref_ptr<vsg::VertexIndexDraw> source, double splitX, double splitZ, double fringe,
                        std::shared_ptr<const earth::EarthSurfaceSnapshot>,std::shared_ptr<earth::TerrainCloudShadow>,
                        const TerrainDisplayPages* previous=nullptr,
                        std::shared_ptr<VulkanGeometryPagePool> geometryPool={},std::string scene={},std::string object={},
                        std::shared_ptr<VulkanTexturePagePool> texturePool={});
    TerrainDisplayPages(const TerrainDisplayPages&) = delete;
    TerrainDisplayPages& operator=(const TerrainDisplayPages&) = delete;

    using Retire=std::function<void(vsg::ref_ptr<vsg::Object>)>;
    bool update(SceneFrameExecutor&, const vsg::Camera&, const vsg::dmat4& localToWorld,const Retire& retire = {},
                render::DevicePageBudget* budget=nullptr,std::span<const render::DevicePageRequest> requests={});
    void requestTextures(vsg::Device&,render::DevicePageBudget&,const vsg::Camera&,const vsg::dmat4&,
                         std::vector<render::DevicePageRequest>&);
    bool dropTextures(const Retire&);
    const Stats& stats() const { return stats_; }
    vsg::ref_ptr<vsg::Group> node() const { return node_; }
    vsg::ref_ptr<vsg::VertexIndexDraw> source() const { return source_; }

private:
    static constexpr size_t pagesPerAxis=4;
    static constexpr size_t pageCount=pagesPerAxis*pagesPerAxis;
    struct Texture {
        vsg::ref_ptr<vsg::Data> image;
        vsg::vec4 remap;
    };
    struct Page {
        std::shared_ptr<std::vector<uint32_t>> sourceIndices;
        vsg::dbox bounds;
        std::future<vsg::ref_ptr<vsg::VertexIndexDraw>> preparation;
        vsg::ref_ptr<vsg::VertexIndexDraw> draw;
        std::future<Texture> texturePreparation;
        Texture readyTexture;
        vsg::ref_ptr<vsg::StateGroup> textured;
        size_t textureBytes=0;
        render::DevicePageRequest demand;
        vsg::ref_ptr<vsg::ImageInfo> candidate;
        VulkanTexturePagePool::Ticket texturePage;
        vsg::vec4 remap;
        unsigned outsideFrames = 0;
    };

    void prepare(Page&);
    void prepareTexture(Page&);
    vsg::ref_ptr<vsg::Group> node_ = vsg::Group::create();
    vsg::ref_ptr<vsg::VertexIndexDraw> source_;
    std::shared_ptr<const earth::EarthSurfaceSnapshot> surface_;
    std::shared_ptr<earth::TerrainCloudShadow> lighting_;
    std::shared_ptr<VulkanGeometryPagePool> geometryPool_;
    std::shared_ptr<VulkanTexturePagePool> texturePool_;
    std::string scene_,object_;
    std::array<Page,pageCount> pages_;
    double fringe_;
    Stats stats_;
};

}
