#pragma once

namespace vsgraysim::viewport3d {

class Viewport3DView;

// Attach a native Vulkan output to the existing Qt controls and published world.
void installNativeVoxelOutput(Viewport3DView&,bool globeOnly=false);

}
