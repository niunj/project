#pragma once
#include <vsg/io/Options.h>
#include <vsg/nodes/Node.h>
#include <string>

namespace vsgraysim {
// Only the old preview windows need a scene node. The importer and the voxel
// representation are independent of this display conversion.
vsg::ref_ptr<vsg::Node> readDisplayAsset(const std::string& file,
        vsg::ref_ptr<const vsg::Options> options = {}, bool doubleSided = false);
vsg::ref_ptr<vsg::Data> readDisplayTexture(const std::string& file);
}
