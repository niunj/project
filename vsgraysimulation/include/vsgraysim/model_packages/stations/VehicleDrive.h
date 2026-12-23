#pragma once
#include "../platform/ah64/Dynamics.h"
#include "../platform/g63/Dynamics.h"
#include "../platform/skywalker_x8/Dynamics.h"
#include "../platform/cg57/Dynamics.h"
#include <string_view>

namespace vsgraysim::stations {
inline const DriveModel* driveModel(std::string_view id){
    static const AH64 rotor;
    static const G63 car;
    if(id=="ah64d")return &rotor;
    if(id=="mercedes-amg-g63")return &car;
    static const SkywalkerX8 wing;
    static const CG57 ship;
    static const SurfaceVessel generic;
    if(id=="skywalker-x8")return &wing;
    if(id=="cg57")return &ship;
    if(id=="surface-vessel")return &generic;
    return nullptr;
}
}
