#pragma once
#include <vsg/nodes/Node.h>
#include <vsg/state/ImageInfo.h>
#include <span>

namespace vsgraysim::render {

struct MaterialImageBinding {
    const vsg::ImageInfo* source;
    const vsg::ImageInfo* resident;
};

// Return a publication with a new descriptor set. Geometry, pipeline and
// unrelated descriptors are retained by reference.
vsg::ref_ptr<vsg::Node> bindMaterialTextures(vsg::ref_ptr<vsg::Node>,std::span<const MaterialImageBinding>);
vsg::ref_ptr<vsg::Node> bindMaterialTexture(vsg::ref_ptr<vsg::Node>,const vsg::ImageInfo& source,
                                            const vsg::ImageInfo& resident);

}
