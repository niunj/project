#pragma once
#include <string>
namespace vsgraysim::viewport3d {
class Viewport3DView;
// Uses the current scene snapshot and navigation camera, with a GPU camera chain.
void installSceneSpectralOutput(Viewport3DView&,const std::string& band);
}
