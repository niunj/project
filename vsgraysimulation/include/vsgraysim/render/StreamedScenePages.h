#pragma once
#include <vsgraysim/render/SceneFrameExecutor.h>

#include <vsgraysim/render/DevicePageBudget.h>
#include <vsg/app/Camera.h>
#include <vsg/nodes/Group.h>
#include <vsg/nodes/VertexIndexDraw.h>
#include <vsg/state/ImageInfo.h>
#include <functional>

namespace vsgraysim::render {

class VulkanGeometryPagePool;

double projectedSceneCoverage(const vsg::Camera&,const vsg::dmat4&,const vsg::dbox&);
uint64_t prepareStreamImage(vsg::Device&,vsg::ImageInfo&);
bool uploadStreamImage(vsg::Device&,SceneFrameExecutor&,vsg::ImageInfo&,DevicePageBudget&,const DevicePageRequest&);

struct TargetPageUploadAllowance {
    uint64_t bytes=2*1024*1024;
    uint32_t pages=4;
};

struct TargetPageStats {
    uint64_t pages=0,streamable=0,visible=0,resident=0,exact=0;
    uint64_t sourceTriangles=0,fallbackTriangles=0,fallbackBytes=0;
    uint64_t largestPageBytes=0,uploadedBytes=0,uploadedPages=0,largestBatchBytes=0;
    uint64_t sharedMaterialBuffers=0,packedOnlyPages=0,sharedBaseBytes=0;
    uint64_t visibleBasePages=0,baseDrawCalls=0;
};

class TargetGeometryPages {
public:
    using Retire=std::function<void(vsg::ref_ptr<vsg::Object>)>;
    static std::shared_ptr<TargetGeometryPages> create(vsg::ref_ptr<vsg::Node>,vsg::Device&,DevicePageBudget&,
        uint32_t mainView,std::shared_ptr<VulkanGeometryPagePool> geometryPool={},std::string scene={},std::string object={},
        const TargetGeometryPages* previous=nullptr);
    ~TargetGeometryPages();
    vsg::ref_ptr<vsg::Node> node() const;
    vsg::Node* source() const;
    double request(const vsg::Camera&,const vsg::dmat4&,bool visible,std::vector<DevicePageRequest>&);
    bool switchPages(vsg::Device&,SceneFrameExecutor&,DevicePageBudget&,std::span<const DevicePageRequest>,
                     TargetPageUploadAllowance&,const Retire&);
    std::vector<std::pair<vsg::ref_ptr<vsg::VertexIndexDraw>,bool>> motionDraws() const;
    TargetPageStats stats() const;
private:
    struct Impl;
    explicit TargetGeometryPages(std::unique_ptr<Impl>);
    std::unique_ptr<Impl> impl_;
};

}
