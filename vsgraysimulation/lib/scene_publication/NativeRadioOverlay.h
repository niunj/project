#pragma once
#include <vsgraysim/earth/VoxelScene.h>
#include <vsgraysim/render/NativeVoxelOverlay.h>

namespace vsgraysim::earth {
// Both the frame metadata and geometry must refer to the displayed snapshot.
const nlohmann::json* radioPresentation(const VoxelSceneSnapshot&);
void appendRadioOverlay(const VoxelSceneSnapshot&,std::vector<render::NativeVoxelOverlayLine>&);
}
