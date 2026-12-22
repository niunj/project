#pragma once

#include <vsgraysim/render/NativeVoxelScene.h>
#include <algorithm>
#include <cmath>
#include <span>
#include <stdexcept>

namespace vsgraysim::render {

// An empty owner denotes an ordinary scene-space lamp. For a mounted
// fixture the position is in the owner's authored local metres, not a
// normalised grid coordinate. Visual subdivision must not move the light.
struct NativeMountedLight {
    std::string object;
    NativeVoxelPointLight source;
};

// Resolve against this frame's pose. An absent owner (removed, fractured,
// not yet streamed) must not leave a phantom lamp at its previous location.
inline void appendNativeLights(NativeVoxelView& view, const NativeVoxelScene& scene,
                               std::span<const NativeMountedLight> mounts) {
    if (view.pointLights.size()+mounts.size()>NativeVoxelView::maxPointLights)
        throw std::invalid_argument("too many native lamps");
    for (const auto& mount:mounts) {
        auto lamp=mount.source;
        if (!std::ranges::all_of(lamp.position,[](float v){return std::isfinite(v);}) ||
            !std::ranges::all_of(lamp.intensity,[](float v){return std::isfinite(v)&&v>=0.f;}) ||
            !std::isfinite(lamp.radiusM)||!std::isfinite(lamp.rangeM)||
            lamp.radiusM<=0.f||lamp.rangeM<=lamp.radiusM)
            throw std::invalid_argument("invalid mounted light");
        if (!mount.object.empty()) {
            const auto owner=std::ranges::find(scene.solids,mount.object,&NativeSolidInstance::object);
            if (owner==scene.solids.end())continue;
            const auto& pose=owner->pose;
            const auto& p=mount.source.position;
            for(size_t axis=0;axis<3;++axis)
                lamp.position[axis]=pose[axis]*p[0]+pose[4+axis]*p[1]+pose[8+axis]*p[2]+pose[12+axis];
        }
        view.pointLights.push_back(lamp);
    }
}

}
