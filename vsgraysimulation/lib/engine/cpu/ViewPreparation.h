#pragma once
#include <vsgraysim/earth/NativeEarthViewSession.h>
#include <vsgraysim/engine/Interaction.h>

namespace vsgraysim::engine {
// Render-owner CPU data, shared by serially prepared cameras of one world.
// These caches contain immutable native pages, never Vulkan allocations.
struct ViewCache {
    earth::NativeVoxelPublication publication;
    earth::NativeTerrainPreparation terrain;
    std::shared_ptr<render::NativeEarth::Group> group=std::make_shared<render::NativeEarth::Group>();
};
void prepareCamera(earth::NativeEarthViewRequest&,ViewCache&,bool earthFixed);
PickResult pickFrame(const earth::NativeEarthViewFrame&,const earth::NativeEarthCamera&,
                     const earth::VoxelSceneSnapshot&,ViewPoint);
}
