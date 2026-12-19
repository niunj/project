#pragma once
#include <vsgraysim/earth/GlassSlab.h>
#include <vsg/nodes/StateGroup.h>
#include <vsg/core/Array.h>
#include <vsg/maths/box.h>
#include <vsg/maths/vec4.h>
#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vector>
#include <functional>
#include <memory>
#include <optional>
#include <array>

namespace vsg { class ImageInfo; }
namespace rockyenv { struct CloudGpuResources; }
namespace vsgraysim::earth {
class EarthSurfaceSnapshot;
struct SurfaceTextureUpdates { size_t stagedBytes=0, reusedBytes=0; };
struct SurfaceInstances {
    vsg::ref_ptr<vsg::vec3Array> translation,scale;
    vsg::ref_ptr<vsg::vec4Array> rotation;
};
// Draw the pinned surface and its co-versioned imagery in its local tangent frame.
vsg::ref_ptr<vsg::StateGroup> makeTerrainDisplay(const EarthSurfaceSnapshot& surface,
    std::optional<vsg::vec4> tint={}, const vsg::StateGroup* previous=nullptr,
    SurfaceTextureUpdates* updates=nullptr,
    const rockyenv::CloudGpuResources* sky=nullptr,const SurfaceInstances* instances=nullptr,bool uniformTint=false,
    const GlassSlab& glass={});
enum class MaterialTexture : uint8_t { BaseColor, Normal, SurfaceProperties, Emission, Count };
using SurfaceMaterialImages=std::array<vsg::ref_ptr<vsg::ImageInfo>,size_t(MaterialTexture::Count)>;
SurfaceMaterialImages surfaceMaterialImages(const vsg::StateGroup&);
/// Preview context only: reproject the pinned surrounding Earth mesh into the
/// physics scene chart and cut out the complete authoritative working windows.
/// No undeformed preview surface may remain beneath an excavated window.
vsg::ref_ptr<vsg::StateGroup> makeTerrainContextDisplay(const EarthSurfaceSnapshot&,
    const simcore::geo::GeoAnchor&,const std::vector<vsg::dbox>& windows,std::function<double(double,double)> seaLevel={});
}
