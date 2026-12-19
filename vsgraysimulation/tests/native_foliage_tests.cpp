#include <vsgraysim/earth/NativeVoxelPublication.h>

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace vsgraysim::earth;
using namespace vsgraysim::render;
using nlohmann::json;

void require(bool condition,const char* description) {
    if(!condition)throw std::runtime_error(description);
}

json calibration(double windSpeed) {
    const json leaf={{"id","authored-leaf-calibration"},{"role","structure"},
        {"source",{{"type","box"},{"dimensions",{2,17,8}},{"origin_m",{0,0,-.2}},{"cell_size_m",.05}}},
        {"physics",{{"motion","static"},{"fracture",false}}},
        {"foliage_wind",{{"pivot_m",{.05,0,0}},{"sway_deg",12.},{"flutter_hz",1.35}}}};
    return {{"format","voxel-scene-v1"},{"weather",{{"initial",{{"wind_speed_mps",windSpeed},{"wind_azimuth_deg",75.}}}}},
        {"objects",json::array({leaf})}};
}

NativeVec3 pivot(const NativeMatrix& pose) {
    return {pose[0]*.05f+pose[12],pose[1]*.05f+pose[13],pose[2]*.05f+pose[14]};
}
}

int main() try {
    using namespace vsgraysim::earth;
    using namespace vsgraysim::render;
    auto scene=VoxelScene::load(calibration(12.));
    NativeVoxelPublication publication;
    const auto initial=scene->snapshot();
    const auto& first=publication.update(initial);
    require(first.solids.size()==1&&!first.draws.empty(),"authored leaf has no native rendering data");
    const auto initialDisplay=first.solids[0].pose;
    require(first.draws[0].pose==initialDisplay,"solid and fallback poses disagree");
    const auto initialBody=initial->objects.begin()->second.pose(initial->tick,initial->fixedStep);
    scene->setPaused(false);
    scene->advanceTo(.32,32);
    const auto next=scene->snapshot();
    const auto& nextDisplay=publication.update(next);
    const auto nextPose=nextDisplay.solids[0].pose;
    const auto fixed=pivot(nextPose);
    require(nextPose!=initialDisplay,"authored leaf did not sway as the simulation advanced");
    require(std::abs(fixed[0]-.05f)<1.e-6f&&std::abs(fixed[1])<1.e-6f&&std::abs(fixed[2])<1.e-6f,
        "leaf pivot drifted away from its attachment");
    require(nextDisplay.draws[0].pose==nextPose&&publication.stats().solidPagesBuilt==0&&
        publication.stats().geometryPagesBuilt==0,"leaf wind rebuilt IDs or geometry");
    require(next->objects.begin()->second.pose(next->tick,next->fixedStep)==initialBody&&
        next->objects.begin()->second.volume==initial->objects.begin()->second.volume,
        "leaf wind altered the physical pose or occupancy");
    auto restored=VoxelScene::load(scene->checkpoint());
    NativeVoxelPublication playback;
    require(playback.update(restored->snapshot()).solids[0].pose==nextPose,"checkpoint changed leaf flutter phase");
    auto calm=VoxelScene::load(calibration(0.));
    const auto still=playback.update(calm->snapshot()).solids[0].pose;
    require(still[0]==1.f&&still[5]==1.f&&still[10]==1.f&&still[12]==0.f,"calm scene moved a leaf");
    std::cout<<"authored leaf pivot, zero page rebuild, deterministic replay, unchanged occupancy and physical pose\n";
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
