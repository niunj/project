#pragma once
#include <string_view>
#include <vsgraysim/render/NativeVoxelScene.h>

#include <glm/glm.hpp>
namespace vsgraysim::viewport3d {
// Procedural cabin in metres relative to the pilot's eyes (X right, Y up, -Z forward).
struct CockpitInterior {
    glm::dvec3 eye{0, 1.2, 0}; // relative to the platform origin
    float halfWidth = .91f;
    float brow = -.30f;
    float windscreenDepth = 1.30f;
    float glassHalfWidth = .285f;
    float glassCentreY = .027f;
    float glassHalfHeight = .181f;
    float glassDepth = 1.02f;
    bool interior = true;
    bool widePanel = false;
    bool splitWindscreen = false;
};
CockpitInterior cockpitInterior(std::string_view category);
struct NativeCabinInterior {
    std::shared_ptr<const render::NativeGeometryPage> geometry;
    std::shared_ptr<const render::NativeTexturePage> palette;
    std::shared_ptr<const render::NativeTexturePage> finish;
};
NativeCabinInterior makeNativeCockpitInterior(const CockpitInterior&);
}
