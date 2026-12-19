#pragma once
#include "CockpitInterior.h"
#include "platform_animation/CockpitModel.h"
#include <array>
#include <vector>

namespace vsgraysim::viewport3d {
using platform_animation::CabinAction;
struct CabinControl {
    CabinAction action;
    glm::vec3 center;
    glm::vec3 normal;
    float radius;
    const char* label;
};
const std::array<CabinControl,12>& fighterCabinControls();
CabinAction pickFighterCabin(glm::vec3 ray,const std::vector<glm::vec3>& occluders);
struct NativeFighterCabin {
    std::shared_ptr<const render::NativeGeometryPage> panel,instruments;
    NativeCabinInterior hull,pane,stick,throttle;
    std::array<NativeCabinInterior,6> switches;
    std::vector<glm::vec3> occluders;
};
NativeFighterCabin makeNativeFighterCabin(const CockpitInterior&);
glm::vec3 cockpitPanelPoint(float u,float v);
}
